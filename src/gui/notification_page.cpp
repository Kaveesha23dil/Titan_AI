#include "notification_page.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>

using namespace SmartNotifications;
namespace {
class OrderedItem : public QTableWidgetItem {
public:
    OrderedItem(const QString &text, qint64 order) : QTableWidgetItem(text) {
        setData(Qt::UserRole + 1, order);
    }
    bool operator<(const QTableWidgetItem &other) const override {
        return data(Qt::UserRole + 1).toLongLong() < other.data(Qt::UserRole + 1).toLongLong();
    }
};

QPushButton *button(QLayout *layout, const QString &label, QWidget *parent, const std::function<void()> &callback) {
    auto *button = new QPushButton(label, parent);
    layout->addWidget(button);
    QObject::connect(button, &QPushButton::clicked, parent, callback);
    return button;
}
QLabel *textLabel(QWidget *parent) {
    auto *label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}
}

NotificationPage::NotificationPage(NotificationManager &manager, Model model, QWidget *parent)
    : QWidget(parent), m_manager(manager), m_model(std::move(model)), m_systemd(manager, m_detector) {
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel("Smart Notifications", this));
    m_overview = textLabel(this);
    m_capabilities = textLabel(this);
    m_status = textLabel(this);
    layout->addWidget(m_overview);
    layout->addWidget(m_capabilities);
    auto *tabs = new QTabWidget(this);
    layout->addWidget(tabs, 1);
    auto *inbox = new QWidget;
    tabs->addTab(inbox, "Inbox");
    auto *list = new QVBoxLayout(inbox);
    auto *filters = new QHBoxLayout;
    list->addLayout(filters);
    m_search = new QLineEdit(inbox);
    m_search->setPlaceholderText("Search title, content, or source");
    filters->addWidget(m_search, 1);
    m_source = new QComboBox;
    m_source->addItem("All sources", -1);
    for (int i = 0; validSource(static_cast<Source>(i)); ++i)
        m_source->addItem(sourceName(static_cast<Source>(i)), i);
    filters->addWidget(m_source);
    m_category = new QComboBox;
    m_category->addItem("All categories", -1);
    for (int i = 0; i <= int(Category::General); ++i)
        m_category->addItem(categoryName(static_cast<Category>(i)), i);
    filters->addWidget(m_category);
    m_priority = new QComboBox;
    m_priority->addItem("All priorities", -1);
    for (int i = 0; i <= int(Priority::Critical); ++i)
        m_priority->addItem(priorityName(static_cast<Priority>(i)), i);
    filters->addWidget(m_priority);
    m_read = new QComboBox;
    m_read->addItems({"Any read state", "Unread", "Read"});
    filters->addWidget(m_read);

    auto *dateFilters = new QHBoxLayout;
    list->addLayout(dateFilters);
    m_dateRange = new QCheckBox("Date range");
    m_from = new QDateEdit(QDate::currentDate().addDays(-7));
    m_through = new QDateEdit(QDate::currentDate());
    m_from->setCalendarPopup(true);
    m_through->setCalendarPopup(true);
    m_deferred = new QCheckBox("Deferred only");
    m_dismissed = new QCheckBox("Include dismissed");
    m_application = new QComboBox;
    m_application->addItem("All applications", QString());
    m_application->addItem("TitanAI", applicationName(Source::Performance));
    m_application->addItem("systemd user manager", applicationName(Source::SystemdUser));
    dateFilters->addWidget(m_application);
    dateFilters->addWidget(m_dateRange);
    dateFilters->addWidget(m_from);
    dateFilters->addWidget(m_through);
    dateFilters->addWidget(m_deferred);
    dateFilters->addWidget(m_dismissed);
    dateFilters->addStretch();

    auto *split = new QSplitter(Qt::Vertical);
    list->addWidget(split, 1);
    m_table = new QTableWidget(0, 6);
    m_table->setHorizontalHeaderLabels({"Notification", "Source", "Category", "Priority", "Time", "State"});
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setSortingEnabled(true);
    m_table->sortItems(4, Qt::DescendingOrder);
    split->addWidget(m_table);
    m_detail = new QPlainTextEdit;
    m_detail->setReadOnly(true);
    split->addWidget(m_detail);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 1);

    auto *actions = new QHBoxLayout;
    list->addLayout(actions);
    button(actions, "Mark read", this, [this] {
        if (const auto record = selected()) m_manager.flags(record->id, true, record->dismissed);
    });
    button(actions, "Mark unread", this, [this] {
        if (const auto record = selected()) m_manager.flags(record->id, false, record->dismissed);
    });
    button(actions, "Dismiss / restore", this, [this] {
        if (const auto record = selected()) m_manager.flags(record->id, record->read, !record->dismissed);
    });
    button(actions, "Delete", this, [this] {
        if (const auto record = selected())
            if (QMessageBox::question(this, "Delete notification", "Delete the selected local inbox record?") == QMessageBox::Yes)
                m_manager.remove(record->id);
    });
    button(actions, "Source rule…", this, [this] { editRule(); });
    button(actions, "Open module", this, [this] { if (auto record = selected()) emit openModule(record->source); });

    auto *summary = new QWidget;
    tabs->addTab(summary, "Summary");
    auto *summaryLayout = new QVBoxLayout(summary);
    auto *shortcuts = new QHBoxLayout;
    summaryLayout->addLayout(shortcuts);
    button(shortcuts, "Summarize unread", this, [this] { summarizeRequest("unread"); });
    button(shortcuts, "Summarize today", this, [this] { summarizeRequest("today"); });
    button(shortcuts, "Important alerts", this, [this] { summarizeRequest("important"); });
    button(shortcuts, "Summarize inbox filter", this, [this] {
        auto current = filter();
        current.read = m_read->currentIndex() == 2;
        summarize(current);
    });
    button(shortcuts, "Cancel", this, [this] {
        m_pendingSummary = false;
        m_focusDigestFrom = {};
        m_summarizer.cancel();
        m_summary->setPlainText("Summary canceled.");
    });
    auto *custom = new QHBoxLayout;
    summaryLayout->addLayout(custom);
    m_query = new QLineEdit;
    m_query->setPlaceholderText("Example: Which workflows failed today?");
    custom->addWidget(m_query, 1);
    button(custom, "Summarize", this, [this] { summarizeRequest(m_query->text()); });
    m_summary = new QPlainTextEdit;
    m_summary->setReadOnly(true);
    summaryLayout->addWidget(m_summary, 2);
    m_references = new QListWidget;
    summaryLayout->addWidget(m_references, 1);
    connect(m_references, &QListWidget::itemActivated, this, [this, tabs, inbox](QListWidgetItem *item) {
        const auto id = item->data(Qt::UserRole).toString();
        Filter all;
        all.includeDismissed = true;
        const auto history = m_manager.records(all);
        const auto found = std::find_if(history.begin(), history.end(), [&](const Notification &record) { return record.id == id; });
        if (found == history.end()) return;
        m_search->clear();
        m_application->setCurrentIndex(0);
        m_source->setCurrentIndex(0);
        m_category->setCurrentIndex(0);
        m_priority->setCurrentIndex(0);
        m_read->setCurrentIndex(0);
        m_dateRange->setChecked(false);
        m_deferred->setChecked(false);
        m_dismissed->setChecked(found->dismissed);
        tabs->setCurrentWidget(inbox);
        for (int row = 0; row < m_table->rowCount(); ++row)
            if (m_table->item(row, 0)->data(Qt::UserRole).toString() == id) {
                m_table->selectRow(row);
                m_table->scrollToItem(m_table->item(row, 0));
                break;
            }
    });

    auto *tools = new QHBoxLayout;
    layout->addLayout(tools);
    button(tools, "Settings…", this, [this] { settings(); });
    button(tools, "Start Focus…", this, [this] { startFocus(); });
    button(tools, "End Focus", this, [this] { m_manager.focus().end(); });
    button(tools, "Review deferred", this, [this, tabs, inbox] {
        tabs->setCurrentWidget(inbox);
        m_deferred->setChecked(true);
    });
    button(tools, "Clear history", this, [this] {
        if (QMessageBox::question(this, "Clear TitanAI inbox", "Delete all local notification records?") == QMessageBox::Yes)
            m_manager.clear();
    });
    layout->addWidget(m_status);

    connect(&m_manager, &NotificationManager::changed, this, [this] {
        if (m_focusDigestFrom.isValid()) showFocusDigest();
        else if (m_pendingSummary || m_references->count() || !m_summary->toPlainText().isEmpty()) {
            m_summarizer.cancel();
            m_pendingSummary = false;
            m_references->clear();
            m_summary->setPlainText("Inbox records changed. Generate another summary.");
        }
        refresh();
    });
    connect(&m_manager, &NotificationManager::settingsChanged, this, &NotificationPage::refresh);
    connect(&m_detector, &NotificationCapabilityDetector::changed, this, &NotificationPage::refresh);
    connect(&m_systemd, &SystemdUserSource::changed, this, &NotificationPage::refresh);
    connect(&m_manager.focus(), &FocusModeManager::stateChanged, this, &NotificationPage::refresh);
    connect(&m_manager.focus(), &FocusModeManager::digestReady, this, [this](int count) {
        m_status->setText(QStringLiteral("Focus ended. %1 popup(s) were deferred.").arg(count));
        m_pendingSummary = false;
        m_summarizer.cancel();
        m_focusDigestFrom = m_manager.focus().startedAt();
        showFocusDigest();
    });
    const QList<QComboBox *> combos{m_application, m_source, m_category, m_priority, m_read};
    for (auto *combo : combos) connect(combo, &QComboBox::currentIndexChanged, this, &NotificationPage::refresh);
    const QList<QCheckBox *> checks{m_dateRange, m_deferred, m_dismissed};
    for (auto *check : checks) connect(check, &QCheckBox::toggled, this, &NotificationPage::refresh);
    connect(m_from, &QDateEdit::dateChanged, this, &NotificationPage::refresh);
    connect(m_through, &QDateEdit::dateChanged, this, &NotificationPage::refresh);
    connect(m_search, &QLineEdit::textChanged, this, &NotificationPage::refresh);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &NotificationPage::showDetails);
    connect(m_query, &QLineEdit::returnPressed, this, [this] { summarizeRequest(m_query->text()); });
    refresh();
}

NotificationPage::~NotificationPage() {
    disconnect(&m_detector, nullptr, this, nullptr);
    disconnect(&m_systemd, nullptr, this, nullptr);
    m_summarizer.cancel();
}

Filter NotificationPage::filter() const {
    Filter filter;
    filter.text = m_search->text().trimmed();
    filter.application = m_application->currentData().toString();
    filter.source = m_source->currentData().toInt();
    filter.category = m_category->currentData().toInt();
    filter.exactPriority = m_priority->currentData().toInt();
    filter.unread = m_read->currentIndex() == 1;
    filter.read = m_read->currentIndex() == 2;
    filter.deferred = m_deferred->isChecked();
    filter.includeDismissed = m_dismissed->isChecked();
    if (m_dateRange->isChecked()) {
        filter.from = m_from->date().startOfDay();
        filter.through = m_through->date().endOfDay();
    }
    return filter;
}

std::optional<Notification> NotificationPage::selected() const {
    const auto *cell = m_table->item(m_table->currentRow(), 0);
    if (!cell) return {};
    const auto id = cell->data(Qt::UserRole).toString();
    const auto found = std::find_if(m_visible.begin(), m_visible.end(), [&](const auto &r) { return r.id == id; });
    return found != m_visible.end() ? std::optional<Notification>(*found) : std::nullopt;
}

void NotificationPage::refresh() {
    const auto selectedRecord = selected();
    m_visible = m_manager.records(filter());
    const auto all = m_manager.records();
    const auto unread = std::count_if(all.begin(), all.end(), [](const auto &r) { return !r.read; });
    const auto important = std::count_if(all.begin(), all.end(), [](const auto &r) { return r.priority >= Priority::High; });
    m_overview->setText(QStringLiteral("%1 notifications · %2 unread · %3 important · %4 events dropped")
                           .arg(all.size()).arg(unread).arg(important).arg(m_manager.dropped()) +
        (all.isEmpty() ? QString() : " · Last collected " + all.first().timestamp.toLocalTime().toString(Qt::ISODate)) +
        (m_manager.focus().active() ? QStringLiteral("\nFocus active · %1 min remaining").arg(m_manager.focus().remainingMinutes()) : QString()));
    const auto cap = m_detector.capabilities();
    m_capabilities->setText(cap.description() + "\n" + m_systemd.status() +
        (cap.serverFeatures.isEmpty() ? QString() : "\nServer capabilities · " + cap.serverFeatures.join(", ")));
    if (!m_manager.error().isEmpty()) m_status->setText(m_manager.error());
    const QSignalBlocker block(m_table);
    m_table->setSortingEnabled(false);
    m_table->setRowCount(int(m_visible.size()));
    for (qsizetype row = 0; row < m_visible.size(); ++row) {
        const auto &r = m_visible.at(row);
        const QStringList cells{r.title, sourceName(r.source), categoryName(r.category), priorityName(r.priority),
                                r.timestamp.toLocalTime().toString(Qt::ISODate),
                                r.dismissed ? "Dismissed" : r.read ? "Read" : "Unread"};
        for (int i = 0; i < cells.size(); ++i) {
            QTableWidgetItem *item;
            if (i == 3) item = new OrderedItem(cells.at(i), int(r.priority));
            else if (i == 4) item = new OrderedItem(cells.at(i), r.timestamp.toMSecsSinceEpoch());
            else item = new QTableWidgetItem(cells.at(i));
            m_table->setItem(int(row), i, item);
        }
        m_table->item(int(row), 0)->setData(Qt::UserRole, r.id);
        m_table->item(int(row), 0)->setToolTip(r.body.left(180));
        if (selectedRecord && selectedRecord->id == r.id) m_table->selectRow(int(row));
    }
    m_table->setSortingEnabled(true);
    showDetails();
}

void NotificationPage::showDetails() {
    const auto r = selected();
    if (!r) { m_detail->clear(); return; }
    m_detail->setPlainText(QStringLiteral("%1\n%2\n\n%3 · %4 · %5\n%6\n%7")
        .arg(r->title, r->body, applicationName(r->source), sourceName(r->source), priorityName(r->priority),
             r->source == Source::SystemdUser ? "Authorized session D-Bus event" : "Internal TitanAI event",
             r->timestamp.toLocalTime().toString(Qt::ISODate)) +
        (r->relatedId.isEmpty() ? QString() : "\nRelated reference · " + r->relatedId));
}

void NotificationPage::summarizeRequest(const QString &request) {
    m_query->setText(request);
    if (auto *tabs = findChild<QTabWidget *>()) tabs->setCurrentIndex(1);
    summarize(NotificationSummarizer::interpret(request));
}

void NotificationPage::showSummary(const Summary &summary, const QList<Notification> &records) {
    m_references->clear();
    m_summary->setPlainText(summary.text + "\n\n" + m_detector.capabilities().description() +
        QStringLiteral("\nEvents dropped in this profile · %1").arg(m_manager.dropped()));
    for (const auto &id : summary.references) {
        const auto found = std::find_if(records.begin(), records.end(), [&](const Notification &r) { return r.id == id; });
        if (found == records.end()) continue;
        auto *item = new QListWidgetItem(found->title + " · " + sourceName(found->source), m_references);
        item->setData(Qt::UserRole, id);
    }
}

void NotificationPage::showFocusDigest() {
    Filter deferred;
    deferred.deferred = true;
    deferred.from = m_focusDigestFrom;
    const auto records = m_manager.records(deferred);
    showSummary(NotificationSummarizer::digest(records), records);
}

void NotificationPage::summarize(Filter filter) {
    m_focusDigestFrom = {};
    m_pendingSummary = true;
    m_references->clear();
    m_summary->setPlainText("Preparing an inbox summary…");
    const auto revision = m_manager.revision();
    const auto records = m_manager.records(filter);
    m_summarizer.summarize(records, m_model(), [this, revision, records](const Summary &summary) {
        m_pendingSummary = false;
        if (revision != m_manager.revision()) {
            m_summary->setPlainText("Inbox records changed. Generate another summary.");
            return;
        }
        showSummary(summary, records);
    });
}

void NotificationPage::settings() {
    QDialog dialog(this);
    dialog.setWindowTitle("Notification privacy and sources");
    auto *form = new QFormLayout(&dialog);
    auto *enabled = new QCheckBox;
    enabled->setChecked(m_manager.collectionEnabled());
    form->addRow("Collect enabled events", enabled);
    auto *days = new QSpinBox;
    days->setRange(1, 365);
    days->setValue(m_manager.retentionDays());
    form->addRow("Retention in days", days);
    auto *limit = new QSpinBox;
    limit->setRange(100, 5000);
    limit->setValue(m_manager.historyLimit());
    form->addRow("Maximum records", limit);
    auto *units = new QLineEdit(m_manager.authorizedUnits().join(", "));
    units->setPlaceholderText("Example: backup.service");
    form->addRow("Authorize user services (comma separated)", units);
    QList<QCheckBox *> sources;
    for (int i = 0; validSource(static_cast<Source>(i)); ++i) {
        auto *source = new QCheckBox;
        source->setChecked(m_manager.rule(static_cast<Source>(i)).collect);
        form->addRow(sourceName(static_cast<Source>(i)), source);
        sources.append(source);
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    m_manager.setCollectionEnabled(false);
    m_manager.setRetention(days->value(), limit->value());
    const auto names = units->text().split(',', Qt::SkipEmptyParts);
    m_manager.setAuthorizedUnits(names);
    for (qsizetype i = 0; i < sources.size(); ++i) {
        const auto source = static_cast<Source>(i);
        auto rule = m_manager.rule(source);
        rule.collect = sources.at(i)->isChecked();
        m_manager.setRule(source, rule);
    }
    m_manager.setCollectionEnabled(enabled->isChecked());
    m_status->setText("Notification settings saved.");
}

void NotificationPage::editRule() {
    const auto record = selected();
    if (!record) return;
    auto rule = m_manager.rule(record->source);
    QDialog dialog(this);
    dialog.setWindowTitle(sourceName(record->source));
    auto *form = new QFormLayout(&dialog);
    auto *mute = new QCheckBox;
    mute->setChecked(rule.mute);
    form->addRow("Mute TitanAI pop-ups", mute);
    auto *category = new QComboBox;
    category->addItem("From event metadata", -1);
    for (int i = 0; i <= int(Category::General); ++i)
        category->addItem(categoryName(static_cast<Category>(i)), i);
    category->setCurrentIndex(qMax(0, category->findData(rule.category)));
    form->addRow("Category for future records", category);
    auto *priority = new QComboBox;
    priority->addItem("From event severity", -1);
    for (int i = 0; i <= int(Priority::Critical); ++i)
        priority->addItem(priorityName(static_cast<Priority>(i)), i);
    priority->setCurrentIndex(qMax(0, priority->findData(rule.priority)));
    form->addRow("Priority for future records", priority);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    rule.mute = mute->isChecked();
    rule.category = category->currentData().toInt();
    rule.priority = priority->currentData().toInt();
    m_manager.setRule(record->source, rule);
}

void NotificationPage::startFocus() {
    QDialog dialog(this);
    dialog.setWindowTitle("TitanAI Focus Mode");
    auto *form = new QFormLayout(&dialog);
    auto *minutes = new QSpinBox;
    minutes->setRange(1, 720);
    QSettings settings(QStringLiteral("TitanAI"), QStringLiteral("TitanAI"));
    minutes->setValue(settings.value("notifications/inbox/focusMinutes", 30).toInt());
    form->addRow("Duration in minutes", minutes);
    auto *critical = new QCheckBox;
    critical->setChecked(settings.value("notifications/inbox/focusCritical", true).toBool());
    form->addRow("Allow critical TitanAI alerts", critical);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted) {
        settings.setValue("notifications/inbox/focusMinutes", minutes->value());
        settings.setValue("notifications/inbox/focusCritical", critical->isChecked());
        m_manager.focus().start(minutes->value(), critical->isChecked());
    }
}
