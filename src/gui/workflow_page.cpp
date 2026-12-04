#include "workflow_page.hpp"

#include "agent/agent.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <algorithm>
#include <QGraphicsView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QDrag>
#include <QDragEnterEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTimeZone>
#include <QTreeWidget>
#include <QUuid>
#include <QVBoxLayout>
#include <QScrollArea>
#include <QPalette>

using namespace Workflow;
namespace {
QString id() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
const QStringList triggerNames{"Manual", "Once", "Daily", "Weekly", "Monthly", "Interval", "Performance threshold", "Notification event"};
const QStringList comparisonNames{"Succeeded", "Failed", "True", "False", "Above", "Below"};

class Canvas : public QGraphicsView {
public:
    using QGraphicsView::QGraphicsView;
    std::function<void(const QString &, QPointF)> add;
protected:
    void dragEnterEvent(QDragEnterEvent *event) override {
        if (event->mimeData()->hasFormat("application/x-titan-workflow-action")) event->acceptProposedAction();
    }
    void dragMoveEvent(QDragMoveEvent *event) override { event->acceptProposedAction(); }
    void dropEvent(QDropEvent *event) override {
        if (!event->mimeData()->hasFormat("application/x-titan-workflow-action")) return;
        add(QString::fromUtf8(event->mimeData()->data("application/x-titan-workflow-action")),
            mapToScene(event->position().toPoint()));
        event->acceptProposedAction();
    }
};

class Palette : public QListWidget {
protected:
    void startDrag(Qt::DropActions) override {
        if (!currentItem()) return;
        auto *mime = new QMimeData;
        mime->setData("application/x-titan-workflow-action", currentItem()->data(Qt::UserRole).toString().toUtf8());
        QDrag drag(this);
        drag.setMimeData(mime);
        drag.exec(Qt::CopyAction);
    }
};

class Node : public QGraphicsRectItem {
public:
    using QGraphicsRectItem::QGraphicsRectItem;
    std::function<void(QPointF)> moved;
    QGraphicsTextItem *label{};
protected:
    void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override {
        QGraphicsRectItem::mouseReleaseEvent(event);
        if (pos() != m_origin) moved(pos());
    }
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override {
        m_origin = pos();
        QGraphicsRectItem::mousePressEvent(event);
    }
private:
    QPointF m_origin;
};

class Change : public QUndoCommand {
public:
    Change(Definition before, Definition after, std::function<void(const Definition &)> set)
        : m_before(std::move(before)), m_after(std::move(after)), m_set(std::move(set)) {}
    void undo() override { m_set(m_before); }
    void redo() override { m_set(m_after); }
private:
    Definition m_before, m_after;
    std::function<void(const Definition &)> m_set;
};

QPushButton *button(QLayout *layout, const QString &title, QWidget *owner, const std::function<void()> &fn) {
    auto *result = new QPushButton(title, owner);
    layout->addWidget(result);
    QObject::connect(result, &QPushButton::clicked, owner, fn);
    return result;
}

QLineEdit *directoryPicker(QFormLayout *form, const QString &label, const QString &value, QWidget *owner) {
    auto *row = new QWidget(owner);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *path = new QLineEdit(value, row);
    path->setReadOnly(true);
    layout->addWidget(path, 1);
    button(layout, "Choose…", row, [path] {
        const auto folder = QFileDialog::getExistingDirectory(path, "Select workflow folder", path->text());
        if (!folder.isEmpty()) path->setText(folder);
    });
    form->addRow(label, row);
    return path;
}
}

WorkflowPage::WorkflowPage(Agent &agent, QWidget *parent)
    : QWidget(parent), m_agent(agent), m_engine(builtInActions()), m_scheduler(m_engine),
      m_planner(m_engine.registry()) {
    auto *layout = new QVBoxLayout(this);
    m_title = new QLabel(this);
    m_title->setTextFormat(Qt::PlainText);
    layout->addWidget(m_title);
    auto *tabs = new QTabWidget(this);
    layout->addWidget(tabs, 1);
    auto *dashboard = new QWidget;
    tabs->addTab(dashboard, "Workflows");
    auto *dash = new QVBoxLayout(dashboard);
    m_dashboard = new QLabel(dashboard);
    dash->addWidget(m_dashboard);
    m_saved = new QListWidget(dashboard);
    dash->addWidget(m_saved);
    auto *editor = new QWidget;
    tabs->addTab(editor, "Builder");
    auto *tools = new QHBoxLayout;
    dash->addLayout(tools);
    button(tools, "New", this, [this, tabs, editor] {
        load({});
        tabs->setCurrentWidget(editor);
    });
    button(tools, "Import", this, [this, tabs, editor] { importWorkflow(); tabs->setCurrentWidget(editor); });
    button(tools, "Templates", this, [this, tabs, editor] { templates(); tabs->setCurrentWidget(editor); });
    button(tools, "Duplicate", this, [this, tabs, editor] {
        if (!m_saved->currentItem()) return;
        const auto selected = m_saved->currentItem()->data(Qt::UserRole).toString();
        for (auto definition : m_scheduler.definitions()) {
            if (selected != definition.id) continue;
            definition.id = id();
            definition.version = 1;
            definition.enabled = false;
            definition.name = definition.name.left(110) + " (copy)";
            load(definition);
            tabs->setCurrentWidget(editor);
            break;
        }
    });
    button(tools, "Delete saved", this, [this] {
        if (!m_saved->currentItem()) return;
        const auto selected = m_saved->currentItem()->data(Qt::UserRole).toString();
        if (QMessageBox::question(this, "Delete workflow", "Remove the selected workflow and disarm its schedule?") ==
            QMessageBox::Yes) m_scheduler.remove(selected);
    });
    connect(m_saved, &QListWidget::itemDoubleClicked, this, [this, tabs, editor](QListWidgetItem *item) {
        for (const auto &definition : m_scheduler.definitions())
            if (definition.id == item->data(Qt::UserRole).toString()) load(definition);
        tabs->setCurrentWidget(editor);
    });

    auto *build = new QVBoxLayout(editor);
    m_request = new QPlainTextEdit(editor);
    m_request->setPlaceholderText("Describe the workflow you want to build");
    m_request->setMaximumHeight(65);
    build->addWidget(m_request);
    auto *ai = new QHBoxLayout;
    build->addLayout(ai);
    button(ai, "Select planning folders", this, [this] { configurePlanningFolders(); });
    m_generate = button(ai, "Generate workflow", this, [this] {
        if (m_request->toPlainText().trimmed().isEmpty()) return;
        m_generate->setEnabled(false);
        m_status->setText("Planning with Ollama…");
        m_planner.generate(m_request->toPlainText(), m_agent.currentModel(), m_folders);
    });
    button(ai, "Workflow settings", this, [this] { configureWorkflow(); });
    auto *split = new QSplitter(editor);
    auto *palette = new Palette;
    palette->setDragEnabled(true);
    palette->setMaximumWidth(190);
    for (const auto &action : m_engine.registry().actions()) {
        auto *item = new QListWidgetItem(action.category + " · " + action.name, palette);
        item->setToolTip(action.description);
        item->setData(Qt::UserRole, action.type);
    }
    split->addWidget(palette);
    m_scene = new QGraphicsScene(this);
    auto *canvas = new Canvas(m_scene);
    canvas->setAcceptDrops(true);
    canvas->setDragMode(QGraphicsView::RubberBandDrag);
    canvas->add = [this](const QString &type, QPointF position) { addAction(type, position); };
    m_view = canvas;
    split->addWidget(canvas);
    auto *inspector = new QWidget;
    inspector->setMaximumWidth(195);
    auto *inspect = new QVBoxLayout(inspector);
    m_inspector = new QLabel(inspector);
    m_inspector->setTextFormat(Qt::PlainText);
    m_inspector->setWordWrap(true);
    inspect->addWidget(m_inspector);
    button(inspect, "Edit action…", this, [this] { configureStep(); });
    inspect->addStretch();
    split->addWidget(inspector);
    split->setStretchFactor(1, 1);
    build->addWidget(split, 1);
    auto *nodes = new QHBoxLayout;
    build->addLayout(nodes);
    auto addSelected = [this, palette] {
        if (palette->currentItem()) addAction(palette->currentItem()->data(Qt::UserRole).toString());
    };
    connect(palette, &QListWidget::itemDoubleClicked, this, addSelected);
    button(nodes, "Add", this, addSelected);
    button(nodes, "Connect", this, [this] { connectNodes(); });
    connect(m_scene, &QGraphicsScene::selectionChanged, this, &WorkflowPage::refreshInspector);
    button(nodes, "Duplicate", this, [this] {
        const auto selected = selection();
        edit([&](Definition &definition) {
            for (auto step : std::as_const(definition.steps)) {
                if (!selected.contains(step.id)) continue;
                step.id = id();
                step.x += 24;
                step.y += 28;
                definition.steps.append(step);
                break;
            }
        });
    });
    button(nodes, "Remove", this, [this] {
        const auto selected = selection();
        edit([&](Definition &definition) {
            definition.steps.removeIf([&](const Step &step) { return selected.contains(step.id); });
            for (auto &step : definition.steps) {
                for (const auto &key : selected) step.dependencies.removeAll(key);
                step.inputs.removeIf([&](const auto &input) { return selected.contains(input.value().step); });
                if (step.condition && selected.contains(step.condition->source.step)) step.condition.reset();
            }
        });
    });
    button(nodes, "+", this, [canvas] { canvas->scale(1.2, 1.2); });
    button(nodes, "−", this, [canvas] { canvas->scale(1 / 1.2, 1 / 1.2); });
    button(nodes, "Fit", this, [this] { if (!m_scene->items().isEmpty()) m_view->fitInView(m_scene->sceneRect(), Qt::KeepAspectRatio); });
    button(nodes, "Undo", this, [this] { m_undo.undo(); });
    button(nodes, "Redo", this, [this] { m_undo.redo(); });
    auto *actions = new QHBoxLayout;
    build->addLayout(actions);
    button(actions, "Validate", this, [this] {
        const auto error = WorkflowSecurityManager::validate(m_definition, m_engine.registry());
        m_status->setText(error.isEmpty() ? "Workflow is valid." : error);
    });
    button(actions, "Preview", this, [this] { review("Workflow preview", false); });
    button(actions, "Save", this, [this] { save(false, false); });
    button(actions, "Approve schedule", this, [this] { save(false, true); });
    button(actions, "Run now", this, [this] { save(true, false); });
    button(actions, "Export", this, [this] { exportWorkflow(); });
    button(actions, "Versions", this, [this] { restoreVersion(); });

    auto *monitor = new QWidget;
    tabs->addTab(monitor, "Executions");
    auto *monitorLayout = new QVBoxLayout(monitor);
    m_runs = new QListWidget(monitor);
    monitorLayout->addWidget(m_runs);
    auto *executionTools = new QHBoxLayout;
    monitorLayout->addLayout(executionTools);
    button(executionTools, "Cancel selected run", this, [this] {
        if (m_runs->currentItem()) m_engine.cancel(m_runs->currentItem()->data(Qt::UserRole).toString());
    });
    button(executionTools, "Pause", this, [this] {
        if (m_runs->currentItem()) m_engine.setPaused(m_runs->currentItem()->data(Qt::UserRole).toString(), true);
    });
    button(executionTools, "Resume", this, [this] {
        if (m_runs->currentItem()) m_engine.setPaused(m_runs->currentItem()->data(Qt::UserRole).toString(), false);
    });
    button(executionTools, "Disarm all schedules", this, [this] { m_scheduler.disarm(); });
    m_history = new QTreeWidget(monitor);
    m_history->setHeaderLabels({"Workflow / step", "State", "Time / details"});
    monitorLayout->addWidget(m_history, 2);
    connect(m_history, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item, int) {
        const auto details = item->data(0, Qt::UserRole).toString();
        if (!details.isEmpty()) {
            QMessageBox box(this);
            box.setWindowTitle("Execution details");
            box.setTextFormat(Qt::PlainText);
            box.setText(details);
            box.exec();
        }
    });

    auto *settings = new QWidget;
    tabs->addTab(settings, "Settings");
    auto *settingsForm = new QFormLayout(settings);
    auto setting = [this, settingsForm](const QString &label, const QString &key, int fallback, int low, int high) {
        auto *value = new QSpinBox;
        value->setRange(low, high);
        value->setValue(m_scheduler.preference(key, fallback));
        settingsForm->addRow(label, value);
        return value;
    };
    auto *workflows = setting("Concurrent workflows", "workflows", 3, 1, 8);
    auto *parallel = setting("Concurrent actions", "actions", 4, 1, 4);
    auto *history = setting("Execution records to retain", "history", 100, 20, 500);
    auto *notices = new QCheckBox;
    notices->setChecked(m_scheduler.preference("notifications", 1));
    settingsForm->addRow("Execution completion notifications", notices);
    settingsForm->addRow("Scheduler", new QLabel("Runs while TitanAI is open"));
    settingsForm->addRow("Approval", new QLabel("Explicit approval for manual runs and armed schedules"));
    auto *saveSettings = new QPushButton("Save workflow preferences");
    settingsForm->addRow(saveSettings);
    connect(saveSettings, &QPushButton::clicked, this, [this, workflows, parallel, history, notices] {
        m_scheduler.setPreferences(workflows->value(), parallel->value(), history->value(), notices->isChecked());
        m_status->setText(m_scheduler.isOwner() ? "Workflow preferences saved." : "Another TitanAI instance owns the workflow runner.");
    });

    m_status = new QLabel(this);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    button(layout, "Stop all workflows", this, [this] { m_scheduler.disarm(); m_engine.stopAll(); });
    connect(&m_planner, &AIWorkflowPlanner::proposal, this, [this](const QJsonObject &object, const QString &message) {
        m_generate->setEnabled(true);
        QString error;
        if (const auto definition = Definition::parse(object, error)) {
            load(*definition);
            m_status->setText(QStringLiteral("%1 steps generated. Open Preview to review order, outputs and permissions.")
                                  .arg(m_definition.steps.size()));
        } else m_status->setText(message);
    });
    connect(&m_engine, &WorkflowEngine::changed, this, &WorkflowPage::refreshMonitor);
    connect(&m_engine, &WorkflowEngine::actionCompleted, this, [this](const QString &action, const QJsonObject &output) {
        if (action == "notify") emit notification(output["message"].toString());
    });
    connect(&m_engine, &WorkflowEngine::finished, this, [this](const QJsonObject &record) {
        emit executionReported(record, m_scheduler.preference("notifications", 1) != 0);
    });
    connect(&m_scheduler, &WorkflowScheduler::updated, this, &WorkflowPage::refreshDashboard);
    connect(&m_scheduler, &WorkflowScheduler::schedulerError, this, [this](const QString &error) {
        m_status->setText(error);
        emit notification(error);
    });
    connect(&m_agent.monitoringService(), &Monitoring::MonitoringService::updated, this, [this] {
        QJsonObject metrics;
        const auto &sample = m_agent.monitoringService().latest();
        if (sample && sample->timestamp.msecsTo(QDateTime::currentDateTimeUtc()) < 15000) {
            if (sample->cpu) metrics["cpu"] = *sample->cpu;
            if (auto memory = sample->memory.usage()) metrics["memory"] = *memory;
            double disk = -1;
            for (const auto &volume : sample->volumes)
                if (volume.total) disk = qMax(disk, volume.usage());
            if (disk >= 0) metrics["disk"] = disk;
        }
        m_scheduler.sample(metrics);
    });
    connect(&m_agent, &Agent::workflowRequested, this, [this, tabs, editor](const QString &request) {
        tabs->setCurrentWidget(editor);
        receiveRequest(request);
    });
    load({});
    refreshDashboard();
    if (!m_scheduler.isOwner()) m_status->setText("Another TitanAI instance owns the workflow runner.");
}

void WorkflowPage::receiveRequest(const QString &request) {
    m_request->setPlainText(request);
    m_status->setText("Select any folders the workflow will use, then generate the proposal.");
    m_request->setFocus();
}

void WorkflowPage::load(Definition definition) {
    if (definition.id.isEmpty()) {
        definition.id = id();
        definition.name = "Untitled workflow";
        definition.trigger.start = QDateTime::currentDateTime().addSecs(3600);
        definition.trigger.zone = QString::fromUtf8(QTimeZone::systemTimeZoneId());
    }
    m_undo.clear();
    m_definition = std::move(definition);
    refreshCanvas();
}

void WorkflowPage::edit(const std::function<void(Definition &)> &change) {
    auto after = m_definition;
    change(after);
    if (after.json() == m_definition.json()) return;
    m_undo.push(new Change(m_definition, after, [this](const Definition &definition) {
        m_definition = definition;
        refreshCanvas();
    }));
}

QStringList WorkflowPage::selection() const {
    QStringList ids;
    for (const auto *item : m_scene->selectedItems()) ids.append(item->data(0).toString());
    return ids;
}

void WorkflowPage::refreshCanvas() {
    m_title->setText("AI Workflow Automation  /  " + m_definition.name);
    const auto selected = selection();
    m_scene->clear();
    QMap<QString, Node *> nodes;
    int index = 0;
    for (const auto &step : m_definition.steps) {
        const auto *action = m_engine.registry().find(step.action);
        auto *node = new Node(0, 0, 180, 67);
        m_scene->addItem(node);
        node->setData(0, step.id);
        const auto background = palette().color(QPalette::Base);
        node->setBrush(background);
        node->setPen(QPen(palette().color(QPalette::Highlight)));
        node->setFlags(QGraphicsItem::ItemIsMovable | QGraphicsItem::ItemIsSelectable);
        node->setPos(step.x || step.y ? QPointF(step.x, step.y) : QPointF((index % 3) * 210, (index / 3) * 106));
        node->setSelected(selected.contains(step.id));
        auto *title = new QGraphicsTextItem(node);
        node->label = title;
        title->setDefaultTextColor(palette().color(QPalette::Text));
        title->setTextWidth(180);
        title->setPlainText(action ? action->name + "\n" + (action->risk == Risk::Write ? "Changes local state" : "Read only") : step.action);
        if (action) node->setToolTip(action->description);
        node->moved = [this, key = step.id](QPointF to) {
            QTimer::singleShot(0, this, [this, key, to] {
                edit([&](Definition &definition) {
                    for (auto &row : definition.steps) if (row.id == key) {
                        row.x = qRound(to.x());
                        row.y = qRound(to.y());
                    }
                });
            });
        };
        nodes.insert(step.id, node);
        ++index;
    }
    for (const auto &step : m_definition.steps)
        for (const auto &source : step.dependencies)
            if (nodes.contains(source)) {
                const QLineF edge(nodes[source]->pos() + QPointF(150, 60), nodes[step.id]->pos() + QPointF(20, 4));
                auto *line = m_scene->addLine(edge, QPen(palette().color(QPalette::Highlight), 2,
                    step.condition && step.condition->source.step == source ? Qt::DashLine : Qt::SolidLine));
                line->setZValue(-1);
            }
    m_scene->setSceneRect(m_scene->itemsBoundingRect().adjusted(-25, -25, 25, 25));
    refreshInspector();
}

void WorkflowPage::refreshInspector() {
    const auto selected = selection();
    for (const auto &step : m_definition.steps) {
        if (!selected.contains(step.id)) continue;
        const auto *action = m_engine.registry().find(step.action);
        if (!action) break;
        QStringList info{action->name, action->description, action->risk == Risk::Write ? "Changes local state" : "Read only"};
        for (auto it = action->inputs.begin(); it != action->inputs.end(); ++it) {
            const auto value = step.parameters.value(it.key());
            QString summary = value.toVariant().toString().left(120);
            if (step.inputs.contains(it.key())) summary = "Linked output";
            else if (step.iterationParameter == it.key()) summary = QStringLiteral("%1 folders").arg(step.collection.size());
            else if (value.isUndefined()) summary = "Required";
            info.append(it.key() + " · " + summary);
        }
        m_inspector->setText(info.join("\n\n"));
        return;
    }
    m_inspector->setText("Select an action to inspect its configuration.");
}

void WorkflowPage::addAction(const QString &type, const std::optional<QPointF> &position) {
    if (!m_engine.registry().find(type) || m_definition.steps.size() >= 64) return;
    edit([&](Definition &definition) {
        Step step;
        step.id = id();
        step.action = type;
        if (position) {
            step.x = qRound(position->x());
            step.y = qRound(position->y());
        }
        definition.steps.append(step);
    });
}

void WorkflowPage::connectNodes() {
    const auto selected = selection();
    if (selected.size() != 2) {
        m_status->setText("Select two actions on the canvas to connect them.");
        return;
    }
    QStringList names;
    for (const auto &key : selected) {
        for (const auto &step : m_definition.steps) {
            if (step.id != key) continue;
            const auto *action = m_engine.registry().find(step.action);
            names.append((action ? action->name : step.action) + " [" + key.left(6) + "]");
        }
    }
    bool confirmed = false;
    const auto upstream = QInputDialog::getItem(this, "Connect actions", "Run this action first",
                                                names, 0, false, &confirmed);
    if (!confirmed || names.size() != 2) return;
    const int index = names.indexOf(upstream);
    const auto first = selected.at(index);
    const auto second = selected.at(1 - index);
    edit([&](Definition &definition) {
        for (auto &step : definition.steps)
            if (step.id == second && !step.dependencies.contains(first)) step.dependencies.append(first);
    });
    const auto error = WorkflowSecurityManager::validate(m_definition, m_engine.registry());
    m_status->setText(error.isEmpty() ? "Actions connected." : error);
}

void WorkflowPage::configureStep() {
    const auto selected = selection();
    if (selected.size() != 1) return;
    const auto match = std::find_if(m_definition.steps.begin(), m_definition.steps.end(),
                                    [&](const Step &step) { return step.id == selected.first(); });
    if (match == m_definition.steps.end()) return;
    Step step = *match;
    const auto *action = m_engine.registry().find(step.action);
    if (!action) return;
    QDialog dialog(this);
    dialog.setWindowTitle(action->name);
    auto *outer = new QVBoxLayout(&dialog);
    auto *scroll = new QScrollArea(&dialog);
    scroll->setWidgetResizable(true);
    auto *body = new QWidget;
    scroll->setWidget(body);
    outer->addWidget(scroll);
    auto *form = new QFormLayout(body);
    auto *help = new QLabel(action->description);
    help->setWordWrap(true);
    form->addRow(help);
    auto *dependencies = new QListWidget;
    dependencies->setSelectionMode(QAbstractItemView::NoSelection);
    dependencies->setMaximumHeight(110);
    form->addRow("Prerequisites", dependencies);
    auto *conditionSource = new QComboBox;
    conditionSource->addItem("Always", QString());
    struct Link { QString step, field; Type type; };
    QList<Link> links;
    for (const auto &other : m_definition.steps) {
        if (other.id == step.id) continue;
        const auto *source = m_engine.registry().find(other.action);
        if (!source) continue;
        const auto label = source->name + " [" + other.id.left(6) + "]";
        auto *item = new QListWidgetItem(label, dependencies);
        item->setData(Qt::UserRole, other.id);
        item->setCheckState(step.dependencies.contains(other.id) ? Qt::Checked : Qt::Unchecked);
        conditionSource->addItem(label + " · state", QStringList{other.id, {}});
        for (auto it = source->outputs.begin(); it != source->outputs.end(); ++it) {
            links.append({other.id, it.key(), it.value()});
            if (it.value() == Type::Number || it.value() == Type::Boolean || it.value() == Type::Percentage)
                conditionSource->addItem(label + " · " + it.key(), QStringList{other.id, it.key()});
        }
    }
    if (step.condition)
        conditionSource->setCurrentIndex(qMax(0, conditionSource->findData(
            QStringList{step.condition->source.step, step.condition->source.output})));
    form->addRow("Condition source", conditionSource);
    auto *comparison = new QComboBox;
    comparison->addItems(comparisonNames);
    if (step.condition) comparison->setCurrentIndex(static_cast<int>(step.condition->comparison));
    form->addRow("Condition", comparison);
    auto *threshold = new QDoubleSpinBox;
    threshold->setRange(-1e9, 1e9);
    if (step.condition) threshold->setValue(step.condition->threshold);
    form->addRow("Threshold", threshold);
    auto *optional = new QCheckBox;
    optional->setChecked(step.optional);
    form->addRow("Allow this step to fail", optional);
    auto *retries = new QSpinBox;
    retries->setRange(0, action->retryable ? 3 : 0);
    retries->setValue(step.retries);
    form->addRow("Transient retries", retries);
    auto *iteration = new QComboBox;
    iteration->addItem("None", QString());
    form->addRow("Repeat over folders", iteration);
    QStringList folders;
    for (const auto &value : step.collection) folders.append(value.toString());
    auto *folderList = new QLabel(folders.join("\n"));
    folderList->setTextFormat(Qt::PlainText);
    folderList->setWordWrap(true);
    form->addRow(folderList);
    auto *folderTools = new QHBoxLayout;
    form->addRow(folderTools);
    button(folderTools, "Add iteration folder", &dialog, [&] {
        if (folders.size() >= 20) return;
        const auto folder = QFileDialog::getExistingDirectory(&dialog, "Select iteration folder");
        if (!folder.isEmpty() && !folders.contains(folder)) folders.append(folder);
        folderList->setText(folders.join("\n"));
    });
    button(folderTools, "Clear iteration", &dialog, [&] {
        folders.clear();
        folderList->clear();
        iteration->setCurrentIndex(0);
    });

    QHash<QString, QLineEdit *> values;
    QHash<QString, QComboBox *> sources;
    for (auto it = action->inputs.begin(); it != action->inputs.end(); ++it) {
        const auto key = it.key();
        const auto value = step.parameters.value(key).toVariant().toString();
        if (it.value() == Type::Directory) {
            values[key] = directoryPicker(form, key, value, &dialog);
            iteration->addItem(key, key);
            if (key == step.iterationParameter) iteration->setCurrentIndex(iteration->count() - 1);
        } else {
            values[key] = new QLineEdit(value);
            form->addRow(key, values[key]);
            auto *source = new QComboBox;
            source->addItem("Use entered value");
            for (const auto &link : links)
                if (link.type == it.value()) source->addItem(link.step.left(6) + " · " + link.field,
                                                            QStringList{link.step, link.field});
            const auto previous = step.inputs.value(key);
            source->setCurrentIndex(qMax(0, source->findData(QStringList{previous.step, previous.output})));
            if (source->count() > 1) form->addRow(key + " source", source);
            else source->hide();
            source->setParent(body);
            sources[key] = source;
        }
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    outer->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(580, 570);
    if (dialog.exec() != QDialog::Accepted) return;
    step.parameters = {};
    step.inputs.clear();
    step.dependencies.clear();
    step.condition.reset();
    step.retries = retries->value();
    step.optional = optional->isChecked();
    step.iterationParameter = iteration->currentData().toString();
    step.collection = step.iterationParameter.isEmpty() ? QJsonArray{} : QJsonArray::fromStringList(folders);
    for (int i = 0; i < dependencies->count(); ++i)
        if (dependencies->item(i)->checkState() == Qt::Checked)
            step.dependencies.append(dependencies->item(i)->data(Qt::UserRole).toString());
    const auto condition = conditionSource->currentData().toStringList();
    if (condition.size() == 2) {
        step.condition = Condition{{condition[0], condition[1]}, static_cast<Comparison>(comparison->currentIndex()),
                                   threshold->value()};
        step.dependencies.append(condition[0]);
    }
    for (auto it = values.begin(); it != values.end(); ++it) {
        const auto key = it.key();
        if (key == step.iterationParameter) continue;
        const auto source = sources.contains(key) ? sources[key]->currentData().toStringList() : QStringList{};
        if (source.size() == 2) {
            step.inputs[key] = {source[0], source[1]};
            step.dependencies.append(source[0]);
        } else {
            const auto value = it.value()->text();
            switch (action->inputs.value(key)) {
            case Type::Number:
            case Type::Percentage: {
                bool ok = false;
                const double number = value.toDouble(&ok);
                if (ok) step.parameters[key] = number;
                break;
            }
            case Type::Boolean:
                if (value == "true" || value == "false") step.parameters[key] = value == "true";
                break;
            default: step.parameters[key] = value; break;
            }
        }
    }
    step.dependencies.removeDuplicates();
    edit([&](Definition &definition) {
        for (auto &row : definition.steps) if (row.id == step.id) row = step;
    });
}

void WorkflowPage::configureWorkflow() {
    QDialog dialog(this);
    dialog.setWindowTitle("Workflow settings");
    auto *form = new QFormLayout(&dialog);
    auto *name = new QLineEdit(m_definition.name);
    name->setMaxLength(120);
    auto *description = new QPlainTextEdit(m_definition.description);
    description->setMaximumHeight(75);
    auto *kind = new QComboBox;
    kind->addItems(triggerNames);
    kind->setCurrentIndex(static_cast<int>(m_definition.trigger.kind));
    const auto zone = QTimeZone(m_definition.trigger.zone.toUtf8());
    const auto initial = m_definition.trigger.start.isValid() ? m_definition.trigger.start :
                                                               QDateTime::currentDateTime().addSecs(3600);
    const auto wallTime = zone.isValid() ? initial.toTimeZone(zone) : initial;
    auto *start = new QDateTimeEdit;
    start->setDate(wallTime.date());
    start->setTime(wallTime.time());
    start->setDisplayFormat("yyyy-MM-dd HH:mm");
    start->setCalendarPopup(true);
    auto *zones = new QComboBox;
    for (const auto &entry : QTimeZone::availableTimeZoneIds()) zones->addItem(QString::fromUtf8(entry));
    zones->setCurrentText(zone.isValid() ? m_definition.trigger.zone : QString::fromUtf8(QTimeZone::systemTimeZoneId()));
    auto spin = [form](const QString &label, int minimum, int maximum, int value) {
        auto *control = new QSpinBox;
        control->setRange(minimum, maximum);
        control->setValue(value);
        form->addRow(label, control);
        return control;
    };
    form->addRow("Name", name);
    form->addRow("Description", description);
    form->addRow("Trigger", kind);
    form->addRow("Start", start);
    form->addRow("Time zone", zones);
    auto *interval = spin("Interval minutes", 1, 10080, m_definition.trigger.intervalMinutes);
    auto *metric = new QComboBox;
    metric->addItems({"cpu", "memory", "disk"});
    metric->setCurrentText(m_definition.trigger.metric);
    form->addRow("Performance metric", metric);
    auto *threshold = spin("Threshold percent", 0, 100, qRound(m_definition.trigger.threshold));
    auto *duration = spin("Threshold duration in seconds", 1, 3600, m_definition.trigger.durationSeconds);
    auto *notification = new QComboBox;
    notification->addItem("Performance warning", "system.alert");
    notification->addItem("Workflow failure", "workflow.failed");
    notification->addItem("Git operation result", "git.result");
    notification->setCurrentIndex(qMax(0, notification->findData(m_definition.trigger.notificationEvent)));
    form->addRow("Notification event", notification);
    auto *limits = spin("Parallel actions", 1, 4, m_definition.concurrency);
    auto *timeout = spin("Workflow deadline in seconds", 1, 900, m_definition.timeoutMs / 1000);
    auto *failure = new QComboBox;
    failure->addItems({"Continue independent actions", "Stop on required failure", "Pause for intervention"});
    failure->setCurrentIndex(static_cast<int>(m_definition.failurePolicy));
    form->addRow("Required step failure", failure);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    edit([&](Definition &definition) {
        definition.name = name->text();
        definition.description = description->toPlainText();
        const QTimeZone selectedZone(zones->currentText().toUtf8());
        const QDateTime selectedStart(start->date(), start->time(), selectedZone);
        definition.trigger = {static_cast<Trigger::Kind>(kind->currentIndex()), selectedStart, zones->currentText(),
                              interval->value(), metric->currentText(), double(threshold->value()), duration->value(), notification->currentData().toString()};
        definition.concurrency = limits->value();
        definition.timeoutMs = timeout->value() * 1000;
        definition.failurePolicy = static_cast<FailurePolicy>(failure->currentIndex());
    });
}

QString WorkflowPage::approvalSummary() const {
    QStringList lines{m_definition.name, m_definition.description,
                      QStringLiteral("%1 steps · %2").arg(m_definition.steps.size())
                          .arg(triggerNames.value(static_cast<int>(m_definition.trigger.kind)))};
    const auto &trigger = m_definition.trigger;
    lines.append(QStringLiteral("On required failure · %1").arg(
        QStringList{"Continue independent actions", "Stop", "Pause for intervention"}.value(
            static_cast<int>(m_definition.failurePolicy))));
    if (trigger.kind == Trigger::Kind::Threshold) {
        lines.append(QStringLiteral("%1 ≥ %2% for %3 seconds").arg(trigger.metric).arg(trigger.threshold).arg(trigger.durationSeconds));
    } else if (trigger.kind == Trigger::Kind::Notification) {
        lines.append("Authorized notification event · " + trigger.notificationEvent);
    } else if (trigger.kind != Trigger::Kind::Manual) {
        lines.append(trigger.start.toTimeZone(QTimeZone(trigger.zone.toUtf8())).toString(Qt::ISODate) + " " + trigger.zone);
        if (trigger.kind == Trigger::Kind::Interval)
            lines.append(QStringLiteral("Every %1 minutes").arg(trigger.intervalMinutes));
    }
    for (const auto &step : m_definition.steps) {
        const auto *action = m_engine.registry().find(step.action);
        if (!action) continue;
        lines.append(QStringLiteral("\n%1 [%2] · %3\n%4")
                         .arg(action->name, step.id.left(6),
                              action->risk == Risk::Write ? "Changes local state" : "Read only", action->description));
        for (auto it = step.parameters.begin(); it != step.parameters.end(); ++it)
            lines.append(it.key() + " = " + it.value().toVariant().toString());
        for (auto it = step.inputs.begin(); it != step.inputs.end(); ++it)
            lines.append(it.key() + " ← " + it->step.left(6) + " / " + it->output);
        for (const auto &value : step.collection)
            lines.append(step.iterationParameter + " = " + value.toVariant().toString());
        QStringList dependencies;
        for (const auto &source : step.dependencies) dependencies.append(source.left(6));
        if (!dependencies.isEmpty()) lines.append("After " + dependencies.join(", "));
        if (step.condition)
            lines.append("If " + step.condition->source.step.left(6) + " " + step.condition->source.output + " " +
                         comparisonNames.value(static_cast<int>(step.condition->comparison)) +
                         (step.condition->comparison >= Comparison::Above ?
                             " " + QString::number(step.condition->threshold) : QString()));
        lines.append("Outputs · " + action->outputs.keys().join(", "));
    }
    return lines.join('\n');
}

bool WorkflowPage::review(const QString &title, bool approval) {
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto *layout = new QVBoxLayout(&dialog);
    auto *summary = new QPlainTextEdit(approvalSummary());
    summary->setReadOnly(true);
    layout->addWidget(summary);
    auto *buttons = new QDialogButtonBox(approval ? QDialogButtonBox::Ok | QDialogButtonBox::Cancel
                                                  : QDialogButtonBox::StandardButtons(QDialogButtonBox::Ok));
    if (approval) {
        buttons->button(QDialogButtonBox::Ok)->setText("Approve workflow");
        buttons->button(QDialogButtonBox::Cancel)->setText("Reject");
    }
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(590, 470);
    return dialog.exec() == QDialog::Accepted;
}

void WorkflowPage::save(bool run, bool arm) {
    const auto error = WorkflowSecurityManager::validate(m_definition, m_engine.registry());
    if (!error.isEmpty()) { m_status->setText(error); return; }
    if (arm && m_definition.trigger.kind == Trigger::Kind::Manual) {
        m_status->setText("Choose an automatic trigger in Workflow settings.");
        return;
    }
    if ((run || arm) && !review(arm ? "Approve automatic execution" : "Approve this run", true)) return;
    auto definition = m_definition;
    if (run) {
        bool alreadySaved = false;
        for (const auto &saved : m_scheduler.definitions()) alreadySaved |= saved.json() == definition.json();
        if (!alreadySaved) {
            definition.enabled = false;
            if (!m_scheduler.save(definition, false)) { m_status->setText("Could not save workflow."); return; }
            load(definition);
        }
        const auto result = m_scheduler.run(definition, true);
        m_status->setText(result.isEmpty() ? "Workflow started. See Executions for progress." : result);
        return;
    }
    definition.enabled = arm;
    if (!m_scheduler.save(definition, arm)) { m_status->setText("Could not save workflow."); return; }
    load(definition);
    m_status->setText(arm ? "Workflow saved and scheduled." : "Workflow saved with scheduling disabled.");
}

void WorkflowPage::refreshMonitor() {
    const auto selected = m_runs->currentItem() ? m_runs->currentItem()->data(Qt::UserRole).toString() : QString();
    m_runs->clear();
    const auto runs = m_engine.active();
    for (auto *item : m_scene->items()) {
        auto *node = dynamic_cast<Node *>(item);
        if (!node || !node->label) continue;
        const auto key = node->data(0).toString();
        QString text = node->label->toPlainText().section('\n', 0, 1);
        for (const auto &run : runs)
            if (run.definition.id == m_definition.id && run.steps.contains(key))
                text += '\n' + stateName(run.steps.value(key).state);
        if (text != node->label->toPlainText()) node->label->setPlainText(text);
    }
    for (const auto &run : runs) {
        int completed = 0;
        for (const auto &step : run.steps) completed += step.state == State::Completed;
        auto *item = new QListWidgetItem(QStringLiteral("%1 · %2/%3 complete · %4 s · %5")
            .arg(run.definition.name).arg(completed).arg(run.steps.size())
            .arg(run.started.secsTo(QDateTime::currentDateTimeUtc())).arg(stateName(run.state)), m_runs);
        item->setData(Qt::UserRole, run.id);
        if (run.id == selected) m_runs->setCurrentItem(item);
        for (const auto &step : run.definition.steps) {
            const auto status = run.steps.value(step.id);
            auto *detail = new QListWidgetItem(QStringLiteral("    %1 · %2 · %3 iterations")
                .arg(m_engine.registry().find(step.action)->name, stateName(status.state)).arg(status.iteration), m_runs);
            detail->setData(Qt::UserRole, run.id);
        }
    }
}

void WorkflowPage::refreshDashboard() {
    m_saved->clear();
    const auto saved = m_scheduler.definitions();
    int scheduled = 0, failed = 0, completed = 0;
    for (const auto &definition : saved) {
        const auto next = WorkflowScheduler::next(definition.trigger, QDateTime::currentDateTimeUtc());
        QString suffix;
        if (m_scheduler.armed(definition)) {
            ++scheduled;
            suffix = next.isValid() ? " · Next " + next.toString(Qt::ISODate) : " · " +
                triggerNames.value(static_cast<int>(definition.trigger.kind));
        } else if (definition.trigger.kind != Trigger::Kind::Manual) suffix = " · Schedule paused";
        auto *item = new QListWidgetItem(definition.name + suffix, m_saved);
        item->setData(Qt::UserRole, definition.id);
    }
    m_history->clear();
    for (const auto &value : m_scheduler.history()) {
        const auto record = value.toObject();
        completed += record["state"] == QJsonValue("Completed");
        failed += record["state"] == QJsonValue("Failed");
        const auto start = QDateTime::fromString(record["started"].toString(), Qt::ISODate);
        const auto end = QDateTime::fromString(record["ended"].toString(), Qt::ISODate);
        auto *item = new QTreeWidgetItem(m_history, {record["name"].toString(), record["state"].toString(),
            QStringLiteral("%1 · %2 s").arg(start.toLocalTime().toString(Qt::ISODate)).arg(start.secsTo(end))});
        item->setData(0, Qt::UserRole, QString::fromUtf8(QJsonDocument(record).toJson()));
        const auto steps = record["steps"].toObject();
        for (auto it = steps.begin(); it != steps.end(); ++it) {
            const auto step = it.value().toObject();
            new QTreeWidgetItem(item, {it.key(), step["state"].toString(), step["error"].toString()});
        }
    }
    m_dashboard->setText(QStringLiteral("%1 workflows · %2 configured schedules · %3 completed · %4 failed")
                             .arg(saved.size()).arg(scheduled).arg(completed).arg(failed));
}

void WorkflowPage::configurePlanningFolders() {
    QDialog dialog(this);
    dialog.setWindowTitle("Planning folders");
    auto *layout = new QVBoxLayout(&dialog);
    auto *list = new QListWidget;
    list->addItems(m_folders);
    layout->addWidget(list);
    button(layout, "Add folder", &dialog, [&] {
        if (list->count() >= 20) return;
        const auto directory = QFileDialog::getExistingDirectory(&dialog, "Select a workflow resource");
        if (WorkflowSecurityManager::safeDirectory(directory) && list->findItems(directory, Qt::MatchExactly).isEmpty())
            list->addItem(directory);
    });
    button(layout, "Remove selected folder", &dialog, [&] { delete list->takeItem(list->currentRow()); });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    m_folders.clear();
    for (int i = 0; i < list->count(); ++i) m_folders.append(list->item(i)->text());
    m_status->setText(QStringLiteral("%1 planning folders selected.").arg(m_folders.size()));
}

void WorkflowPage::templates() {
    const QStringList names{"Daily Project Backup", "Weekly Git Activity Report", "System Performance Monitoring",
                            "Development Environment Setup", "Project Architecture Report",
                            "Downloads Folder Organization", "Daily System Health Check", "Repository Change Summary"};
    auto labels = names;
    const auto custom = m_scheduler.templates();
    for (const auto &definition : custom) labels.append(definition.name + " · " + definition.id.left(6));
    const QString saveLabel = "Save the current workflow as a template…";
    labels.append(saveLabel);
    bool ok = false;
    const auto name = QInputDialog::getItem(this, "Workflow templates", "Template", labels, 0, false, &ok);
    if (!ok) return;
    if (name == saveLabel) {
        m_status->setText(m_scheduler.saveTemplate(m_definition) ? "Template saved with resource selections cleared." :
                          "Could not save the template. Validate the workflow and check the 32-template limit.");
        return;
    }
    const auto customIndex = labels.indexOf(name) - names.size();
    if (customIndex >= 0) {
        auto definition = custom.at(customIndex);
        definition.id = id();
        load(definition);
        m_status->setText("Configure resource selections before approval.");
        return;
    }
    load({});
    m_definition.name = name;
    auto add = [this](const QString &action) -> Step & {
        Step step;
        step.id = "step_" + QString::number(m_definition.steps.size() + 1);
        step.action = action;
        m_definition.steps.append(step);
        return m_definition.steps.last();
    };
    auto report = [&](QString source) {
        auto &step = add("save_report");
        step.dependencies = {source};
        step.inputs.insert("markdown", {source, "markdown"});
    };
    switch (names.indexOf(name)) {
    case 0: add("backup_directory"); m_definition.trigger.kind = Trigger::Kind::Daily; break;
    case 1: report(add("git_status").id); m_definition.trigger.kind = Trigger::Kind::Weekly; break;
    case 2:
        add("notify").parameters["message"] = "The CPU usage threshold was reached.";
        m_definition.trigger.kind = Trigger::Kind::Threshold;
        m_definition.trigger.metric = "cpu";
        break;
    case 3: add("launch_application"); break;
    case 4: report(add("analyze_project").id); break;
    case 5: report(add("organize_preview").id); break;
    case 6: {
        QHash<QString, Reference> inputs;
        QStringList dependencies;
        for (const QString &metric : {QStringLiteral("cpu"), QStringLiteral("memory"), QStringLiteral("disk")}) {
            const auto key = add(metric).id;
            inputs.insert(metric, {key, "percent"});
            dependencies.append(key);
        }
        auto &summary = add("system_report");
        summary.dependencies = dependencies;
        summary.inputs = inputs;
        report(summary.id);
        m_definition.trigger.kind = Trigger::Kind::Daily;
        break;
    }
    case 7: report(add("git_status").id); break;
    default: break;
    }
    refreshCanvas();
    m_status->setText("Configure the actions and review the trigger before approval.");
}

void WorkflowPage::importWorkflow() {
    const auto path = QFileDialog::getOpenFileName(this, "Import workflow", {}, "Workflow JSON (*.json)");
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 262144) {
        m_status->setText("Could not read the workflow file within the import limit.");
        return;
    }
    QString error;
    auto definition = Definition::parse(QJsonDocument::fromJson(file.readAll()).object(), error);
    if (definition) error = WorkflowSecurityManager::validate(*definition, m_engine.registry());
    if (!definition || !error.isEmpty()) { m_status->setText(error); return; }
    definition->id = id();
    definition->version = 1;
    definition->enabled = false;
    load(*definition);
    m_status->setText("Imported workflow is ready for local review and approval.");
}

void WorkflowPage::exportWorkflow() {
    const auto error = WorkflowSecurityManager::validate(m_definition, m_engine.registry());
    if (!error.isEmpty()) { m_status->setText(error); return; }
    const auto path = QFileDialog::getSaveFileName(this, "Export workflow", "workflow.json", "Workflow JSON (*.json)");
    if (path.isEmpty()) return;
    auto definition = m_definition;
    definition.enabled = false;
    const auto data = QJsonDocument(definition.json()).toJson();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        m_status->setText("Could not export workflow.");
    else m_status->setText("Workflow exported.");
}

void WorkflowPage::restoreVersion() {
    const auto versions = m_scheduler.versions(m_definition.id);
    QStringList labels;
    for (const auto &version : versions)
        labels.append(QStringLiteral("Version %1 · %2").arg(version["version"].toInt()).arg(version["modified"].toString()));
    if (labels.isEmpty()) { m_status->setText("Save the workflow to start its revision history."); return; }
    bool ok = false;
    const auto label = QInputDialog::getItem(this, "Workflow versions", "Restore into the editor", labels, 0, false, &ok);
    if (!ok) return;
    QString error;
    auto definition = Definition::parse(versions.at(labels.indexOf(label)), error);
    if (!definition) { m_status->setText(error); return; }
    definition->enabled = false;
    load(*definition);
    m_status->setText("Revision loaded. Save it as a new version or approve its schedule.");
}
