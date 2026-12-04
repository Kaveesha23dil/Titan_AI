#include "memory_page.hpp"

#include "agent/agent.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

using namespace PersonalMemory;

namespace {
QPushButton *button(QLayout *layout, const QString &label, QWidget *parent, const std::function<void()> &callback) {
    auto *button = new QPushButton(label, parent);
    layout->addWidget(button);
    QObject::connect(button, &QPushButton::clicked, parent, callback);
    return button;
}
QString date(const QDateTime &value) { return value.isValid() ? value.toLocalTime().toString(Qt::ISODate) : QString(); }
}

MemoryPage::MemoryPage(Agent &agent, Workflows workflows, QWidget *parent)
    : QWidget(parent), m_agent(agent), m_workflows(std::move(workflows)), m_memory(agent.memory()) {
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel("AI Memory", this));
    m_overview = new QLabel(this);
    m_overview->setTextFormat(Qt::PlainText);
    m_overview->setWordWrap(true);
    layout->addWidget(m_overview);
    auto *filters = new QHBoxLayout;
    layout->addLayout(filters);
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("Search memories");
    filters->addWidget(m_search, 1);
    m_category = new QComboBox(this);
    m_category->addItem("All categories", -1);
    for (int i = 0; i <= int(Category::Temporary); ++i)
        m_category->addItem(categoryName(static_cast<Category>(i)), i);
    filters->addWidget(m_category);
    m_project = new QComboBox(this);
    filters->addWidget(m_project);
    m_table = new QTableWidget(0, 6, this);
    m_table->setHorizontalHeaderLabels({"Topic", "Category", "Scope", "Created", "Source", "Status"});
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(m_table, 1);
    auto *actions = new QHBoxLayout;
    layout->addLayout(actions);
    button(actions, "New memory", this, [this] { handleRequest("create", {}); });
    button(actions, "View or edit", this, [this] { if (auto record = selected()) edit(*record); });
    button(actions, "Delete", this, [this] {
        auto record = selected();
        if (!record || QMessageBox::question(this, "Delete memory", "Delete the selected memory and its embedding?") != QMessageBox::Yes) return;
        m_memory.remove(*record, [this](const QString &error) { setStatus(error, "Memory deleted."); });
    });
    button(actions, "Clear records…", this, [this] { bulkDelete(); });
    auto *privacy = new QHBoxLayout;
    layout->addLayout(privacy);
    button(privacy, "Settings", this, [this] { settings(); });
    button(privacy, "Import note…", this, [this] { importRecord(); });
    button(privacy, "Export memories…", this, [this] { exportRecords(); });
    button(privacy, "Chat workflow…", this, [this] {
        QStringList labels{"None"}, ids{QString()};
        for (const auto &workflow : m_workflows()) {
            labels.append(workflow.name + " · " + workflow.id.left(6));
            ids.append(workflow.id);
        }
        bool ok = false;
        const auto label = QInputDialog::getItem(this, "Workflow memory scope", "Include this workflow in chat",
             labels, qMax(0, ids.indexOf(m_agent.memoryContext().workflow)), false, &ok);
        if (ok) {
            m_agent.setMemoryWorkflow(ids.at(labels.indexOf(label)));
            m_status->setText("Chat workflow scope · " + label);
        }
    });

    m_suggestion = new QLabel(this);
    m_suggestion->setTextFormat(Qt::PlainText);
    m_suggestion->setWordWrap(true);
    layout->addWidget(m_suggestion);
    auto *candidateActions = new QHBoxLayout;
    layout->addLayout(candidateActions);
    m_approve = button(candidateActions, "Review suggestion", this, [this] { if (auto r = m_memory.candidate()) edit(*r, true); });
    m_dismiss = button(candidateActions, "Dismiss", this, [this] { m_memory.dismiss(false); });
    m_block = button(candidateActions, "Never suggest this category", this, [this] { m_memory.dismiss(true); });
    m_status = new QLabel(this);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    connect(&m_memory, &MemoryManager::changed, this, &MemoryPage::refresh);
    connect(&m_memory, &MemoryManager::candidateChanged, this, &MemoryPage::filter);
    connect(&m_agent.projectAnalyzer(), &ProjectAnalysis::ProjectAnalyzer::changed, this, &MemoryPage::filter);
    connect(m_search, &QLineEdit::textChanged, this, &MemoryPage::filter);
    connect(m_category, &QComboBox::currentIndexChanged, this, &MemoryPage::filter);
    connect(m_project, &QComboBox::currentIndexChanged, this, &MemoryPage::filter);
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this] { if (auto r = selected()) edit(*r); });
    refresh();
}

void MemoryPage::setStatus(const QString &error, const QString &success) {
    m_status->setText(error.isEmpty() ? success : error);
}

void MemoryPage::refresh() {
    const auto version = ++m_refresh;
    m_memory.list([this, version](QList<Record> records, const QString &error) {
        if (version != m_refresh) return;
        if (!error.isEmpty()) m_status->setText(error);
        m_records = std::move(records);
        filter();
    });
}

void MemoryPage::filter() {
    const auto rememberedProject = m_project->currentData().toString();
    {
        const QSignalBlocker blocker(m_project);
        m_project->clear();
        m_project->addItem("All scopes", QString());
        m_project->addItem("Global only", QStringLiteral(":global"));
        for (const auto &project : m_agent.projectAnalyzer().projects())
            m_project->addItem(project.name, project.id);
        for (const auto &record : m_records)
            if (record.scope == Scope::Project && m_project->findData(record.scopeId) < 0)
                m_project->addItem(record.scopeId, record.scopeId);
        m_project->setCurrentIndex(qMax(0, m_project->findData(rememberedProject)));
    }
    const auto prefs = m_memory.preferences();
    const auto *active = m_agent.projectAnalyzer().activeProject();
    const auto current = selected();
    int counts[5]{};
    m_table->setRowCount(0);
    const auto query = m_search->text().trimmed();
    const int category = m_category->currentData().toInt();
    const auto project = m_project->currentData().toString();
    for (const auto &record : m_records) {
        ++counts[int(record.category)];
        if ((category >= 0 && int(record.category) != category) ||
            (project == ":global" && record.scope != Scope::Global) ||
            (!project.isEmpty() && project != ":global" && (record.scope != Scope::Project || record.scopeId != project)) ||
            (!query.isEmpty() && !(record.topic + " " + record.content).contains(query, Qt::CaseInsensitive))) continue;
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        const QString status = record.expires.isValid() && record.expires <= QDateTime::currentDateTimeUtc() ?
            "Expired" : record.sensitivity == Sensitivity::Sensitive ? "Sensitive · approved" : "Approved";
        const QStringList cells{record.topic, categoryName(record.category), scopeName(record.scope), date(record.created),
                                sourceName(record.source), status};
        for (int column = 0; column < cells.size(); ++column)
            m_table->setItem(row, column, new QTableWidgetItem(cells.at(column)));
        m_table->item(row, 0)->setData(Qt::UserRole, record.id);
        if (current && current->id == record.id) m_table->selectRow(row);
    }
    m_overview->setText(QStringLiteral("%1 memories · %2 · Active project %3\nPreferences %4 · Projects %5 · Conversations %6 · Workflows %7 · Temporary %8")
        .arg(m_records.size()).arg(prefs.enabled ? "Storage enabled" : "Storage disabled", active ? active->name : "None")
        .arg(counts[0]).arg(counts[1]).arg(counts[2]).arg(counts[3]).arg(counts[4]) +
        (m_records.isEmpty() ? QString() : "\nLast update " + date(m_records.first().updated)));
    const auto suggestion = m_memory.candidate();
    m_suggestion->setVisible(suggestion.has_value());
    m_approve->setVisible(suggestion.has_value());
    m_dismiss->setVisible(suggestion.has_value());
    m_block->setVisible(suggestion.has_value());
    if (suggestion) m_suggestion->setText("Suggested memory · " + suggestion->topic + "\n" + suggestion->content);
}

std::optional<Record> MemoryPage::selected() const {
    const auto *item = m_table->item(m_table->currentRow(), 0);
    if (!item) return {};
    const auto id = item->data(Qt::UserRole).toString();
    for (const auto &record : m_records) if (record.id == id) return record;
    return {};
}

void MemoryPage::handleRequest(const QString &intent, const QString &text) {
    if (intent == "review") {
        m_search->setText(text);
        m_status->setText("Select a matching memory to edit or delete. Clear the search to browse all memories.");
        return;
    }
    if (!m_memory.preferences().enabled) {
        m_status->setText("Enable memory storage in Settings before saving a note.");
        return;
    }
    const auto context = m_agent.memoryContext();
    Record record;
    record.content = text;
    record.conversationId = context.conversation;
    record.scope = m_memory.preferences().defaultScope;
    if (record.scope == Scope::Project) record.scopeId = context.project;
    if (record.scope == Scope::Conversation) record.scopeId = context.conversation;
    if (intent == "project-note" && !context.project.isEmpty()) {
        record.category = Category::Project;
        record.scope = Scope::Project;
        record.scopeId = context.project;
        record.source = Source::ProjectNote;
    }
    if (m_memory.preferences().expiresDays)
        record.expires = QDateTime::currentDateTimeUtc().addDays(m_memory.preferences().expiresDays);
    edit(record);
}

void MemoryPage::edit(Record record, bool suggestion) {
    const bool editable = m_memory.preferences().enabled;
    if (!editable && record.id.isEmpty()) { m_status->setText("Enable memory storage to save a note."); return; }
    QDialog dialog(this);
    dialog.setWindowTitle(!editable ? "View memory" : record.id.isEmpty() ? "Approve new memory" : "Review memory update");
    auto *form = new QFormLayout(&dialog);
    auto *topic = new QLineEdit(record.topic);
    topic->setMaxLength(120);
    auto *content = new QPlainTextEdit(record.content);
    auto *category = new QComboBox;
    for (int i = 0; i <= int(Category::Temporary); ++i) category->addItem(categoryName(static_cast<Category>(i)), i);
    category->setCurrentIndex(int(record.category));
    auto *scope = new QComboBox;
    scope->addItem("Global", QStringList{QString::number(int(Scope::Global)), QString()});
    for (const auto &project : m_agent.projectAnalyzer().projects())
        scope->addItem("Project · " + project.name, QStringList{QString::number(int(Scope::Project)), project.id});
    const auto context = m_agent.memoryContext();
    if (!context.conversation.isEmpty())
        scope->addItem("Current conversation", QStringList{QString::number(int(Scope::Conversation)), context.conversation});
    for (const auto &workflow : m_workflows())
        scope->addItem("Workflow · " + workflow.name, QStringList{QString::number(int(Scope::Workflow)), workflow.id});
    const QStringList scopeKey{QString::number(int(record.scope)), record.scopeId};
    if (record.scope != Scope::Global && scope->findData(scopeKey) < 0)
        scope->addItem(scopeName(record.scope) + " · " +
                       (record.scopeId.isEmpty() ? "Select an available scope" : record.scopeId), scopeKey);
    scope->setCurrentIndex(qMax(0, scope->findData(scopeKey)));
    auto *sensitive = new QCheckBox("Mark as sensitive");
    sensitive->setChecked(record.sensitivity == Sensitivity::Sensitive || looksSensitive(record.content));
    auto *expiry = new QCheckBox("Expire on");
    expiry->setChecked(record.expires.isValid());
    auto *expires = new QDateTimeEdit(record.expires.isValid() ? record.expires.toLocalTime() :
                                                               QDateTime::currentDateTime().addDays(1));
    expires->setCalendarPopup(true);
    expires->setDisplayFormat("yyyy-MM-dd HH:mm");
    expires->setEnabled(expiry->isChecked());
    connect(expiry, &QCheckBox::toggled, expires, &QDateTimeEdit::setEnabled);
    form->addRow("Topic", topic);
    form->addRow("Content", content);
    form->addRow("Category", category);
    form->addRow("Scope", scope);
    form->addRow(sensitive);
    form->addRow(expiry, expires);
    auto *provenance = new QLabel(sourceName(record.source) + (record.conversationId.isEmpty() ? QString() :
                                       "\nConversation " + record.conversationId));
    provenance->setTextFormat(Qt::PlainText);
    provenance->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow("Source", provenance);
    if (!record.id.isEmpty()) form->addRow("Last updated", new QLabel(date(record.updated)));
    auto *errorLabel = new QLabel;
    errorLabel->setWordWrap(true);
    errorLabel->setTextFormat(Qt::PlainText);
    form->addRow(errorLabel);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Save)->setText("Approve and save");
    if (!editable) {
        topic->setReadOnly(true);
        content->setReadOnly(true);
        category->setEnabled(false);
        scope->setEnabled(false);
        sensitive->setEnabled(false);
        expiry->setEnabled(false);
        expires->setEnabled(false);
        buttons->button(QDialogButtonBox::Save)->hide();
        buttons->button(QDialogButtonBox::Cancel)->setText("Close");
    }
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        record.topic = topic->text();
        record.content = content->toPlainText();
        record.category = static_cast<Category>(category->currentData().toInt());
        const auto target = scope->currentData().toStringList();
        record.scope = static_cast<Scope>(target.value(0).toInt());
        record.scopeId = target.value(1);
        record.expires = expiry->isChecked() ? expires->dateTime().toUTC() : QDateTime{};
        record.sensitivity = sensitive->isChecked() ? Sensitivity::Sensitive : Sensitivity::Ordinary;
        const auto error = validate(record, m_memory.preferences().sensitive);
        if (!error.isEmpty()) { errorLabel->setText(error); return; }
        dialog.accept();
    });
    dialog.resize(560, 440);
    if (dialog.exec() != QDialog::Accepted) return;
    const auto savedTopic = record.topic.trimmed();
    m_memory.save(std::move(record), true, [this, suggestion, savedTopic](const QString &error) {
        if (suggestion && error.isEmpty()) m_memory.dismiss(false);
        setStatus(error, "Saved memory · " + savedTopic);
    });
}

void MemoryPage::settings() {
    QDialog dialog(this);
    dialog.setWindowTitle("Memory privacy and retrieval settings");
    auto *form = new QFormLayout(&dialog);
    auto prefs = m_memory.preferences();
    auto checkbox = [form](const QString &label, bool checked) {
        auto *box = new QCheckBox;
        box->setChecked(checked);
        form->addRow(label, box);
        return box;
    };
    auto *enabled = checkbox("Enable memory storage", prefs.enabled);
    auto *retrieval = checkbox("Use relevant memories in chat", prefs.retrieval);
    auto *semantic = checkbox("Enable local semantic search", prefs.semantic);
    auto *suggestions = checkbox("Suggest memories from new chat messages", prefs.suggestions);
    auto *sensitive = checkbox("Allow sensitive notes for manual inspection", prefs.sensitive);
    auto *defaultScope = new QComboBox;
    defaultScope->addItems({"Global", "Active project", "Current conversation"});
    defaultScope->setCurrentIndex(int(prefs.defaultScope));
    form->addRow("Default scope", defaultScope);
    auto spin = [form](const QString &label, int minimum, int maximum, int value) {
        auto *control = new QSpinBox;
        control->setRange(minimum, maximum);
        control->setValue(value);
        form->addRow(label, control);
        return control;
    };
    auto *expiry = spin("Default expiration days (0 for no expiration)", 0, 365, prefs.expiresDays);
    auto *limit = spin("Maximum stored records", 1, 2000, prefs.limit);
    auto *results = spin("Maximum memories per answer", 1, 8, prefs.resultLimit);
    auto *weight = spin("Semantic ranking weight", 0, 100, prefs.semanticWeight);
    auto *path = new QLabel(m_memory.directory());
    path->setTextFormat(Qt::PlainText);
    path->setWordWrap(true);
    path->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow("Private storage", path);
    auto *index = new QPushButton("Index approved notes");
    form->addRow(index);
    connect(index, &QPushButton::clicked, &dialog, [this, index] {
        m_memory.indexExisting();
        index->setText("Indexing requested with saved settings");
        index->setEnabled(false);
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    prefs = {enabled->isChecked(), retrieval->isChecked(), semantic->isChecked(), suggestions->isChecked(),
             sensitive->isChecked(), static_cast<Scope>(defaultScope->currentIndex()), expiry->value(),
             limit->value(), results->value(), weight->value()};
    m_memory.setPreferences(prefs);
    m_status->setText("Memory settings saved.");
}

void MemoryPage::bulkDelete() {
    bool ok = false;
    const QStringList choices{"Expired memories", "Selected project", "Conversation-derived memories", "All memories"};
    const auto choice = QInputDialog::getItem(this, "Clear memory records", "Records to delete", choices, 0, false, &ok);
    if (!ok) return;
    const QList<Selection> selections{Selection::Expired, Selection::Project, Selection::ConversationDerived, Selection::All};
    const auto selection = selections.at(choices.indexOf(choice));
    const auto project = m_project->currentData().toString();
    if (selection == Selection::Project && (project.isEmpty() || project == ":global")) {
        m_status->setText("Select a project filter first.");
        return;
    }
    if (QMessageBox::question(this, "Confirm deletion", "Delete these records and their embeddings from TitanAI?") != QMessageBox::Yes)
        return;
    m_memory.clear(selection, project, [this](const QString &error) {
        setStatus(error, "Records cleared. Suggestions can be re-enabled in Settings.");
    });
}

void MemoryPage::exportRecords() {
    if (QMessageBox::question(this, "Export personal memory",
        "Export approved notes, including sensitive and expired notes, as an unencrypted JSON file?") != QMessageBox::Yes) return;
    const auto path = QFileDialog::getSaveFileName(this, "Export memories", "titan-memory.json", "JSON (*.json)");
    if (path.isEmpty()) return;
    m_memory.list([this, path](const QList<Record> &records, const QString &error) {
        if (!error.isEmpty()) { m_status->setText(error); return; }
        QJsonArray exported;
        for (const auto &record : records) exported.append(record.json());
        const auto bytes = QJsonDocument(QJsonObject{{"schema", 1}, {"memories", exported}}).toJson();
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
            file.write(bytes) != bytes.size() || !file.commit()) {
            m_status->setText("Could not write a private memory export.");
            return;
        }
        m_status->setText("Memory export saved. Manage copies separately from the memory database.");
    });
}

void MemoryPage::importRecord() {
    const auto path = QFileDialog::getOpenFileName(this, "Import memory note", {}, "JSON (*.json)");
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024 * 1024) {
        m_status->setText("Could not read the export within its size limit.");
        return;
    }
    const auto object = QJsonDocument::fromJson(file.readAll()).object();
    const auto notes = object["memories"].toArray();
    if (object["schema"].toInt(-1) != 1 || notes.isEmpty() || notes.size() > 2000) {
        m_status->setText("Choose a valid version 1 memory export.");
        return;
    }
    QStringList labels;
    QList<Record> options;
    for (const auto &note : notes) {
        auto record = Record::fromJson(note.toObject());
        if (!validate(record, m_memory.preferences().sensitive).isEmpty()) continue;
        options.append(record);
        labels.append(QStringLiteral("%1. %2").arg(options.size()).arg(record.topic));
    }
    if (options.isEmpty()) { m_status->setText("No importable notes in this file."); return; }
    bool ok = false;
    const auto choice = QInputDialog::getItem(this, "Import one memory", "Review and approve a note",
                                              labels, 0, false, &ok);
    if (ok) edit(options.at(labels.indexOf(choice)));
}
