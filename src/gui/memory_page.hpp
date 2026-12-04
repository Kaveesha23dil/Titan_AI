#pragma once

#include "memory/memory_manager.hpp"
#include "workflow/workflow_engine.hpp"

#include <QWidget>

class Agent;
class QComboBox;
class QLabel;
class QLineEdit;
class QTableWidget;
class QPushButton;

class MemoryPage : public QWidget {
    Q_OBJECT
public:
    using Workflows = std::function<QList<Workflow::Definition>()>;
    explicit MemoryPage(Agent &agent, Workflows workflows, QWidget *parent = nullptr);
    void handleRequest(const QString &intent, const QString &text);
private:
    void refresh();
    void filter();
    void edit(PersonalMemory::Record record, bool suggestion = false);
    void settings();
    void bulkDelete();
    void exportRecords();
    void importRecord();
    void setStatus(const QString &error, const QString &success);
    std::optional<PersonalMemory::Record> selected() const;
    Agent &m_agent;
    Workflows m_workflows;
    PersonalMemory::MemoryManager &m_memory;
    QList<PersonalMemory::Record> m_records;
    QLineEdit *m_search{};
    QComboBox *m_category{}, *m_project{};
    QLabel *m_overview{}, *m_status{}, *m_suggestion{};
    QPushButton *m_approve{}, *m_dismiss{}, *m_block{};
    QTableWidget *m_table{};
    quint64 m_refresh{};
};
