#pragma once

#include "git_assistant/git_assistant.hpp"
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QTableWidget;
class QTabWidget;

class GitAssistantPage : public QWidget {
    Q_OBJECT
public:
    explicit GitAssistantPage(GitAssistant::Assistant &assistant, QWidget *parent = nullptr);
    void setModel(const QString &model, bool ready);
private:
    void refreshSelection();
    void render(const GitAssistant::Status &status, const QString &branches, const QString &remotes);
    void display(const QString &kind, const QByteArray &content);
    void analyze(GitAssistant::Analysis mode);
    QString selectedPath() const;
    void branchOperation(GitAssistant::Action action);
    void history(int newOffset);

    GitAssistant::Assistant &m_assistant;
    QString m_model, m_historyPath, m_historyRef;
    bool m_ready{};
    int m_offset{};
    QComboBox *m_repos{}, *m_diffMode{}, *m_format{}, *m_local{}, *m_left{}, *m_right{}, *m_conflictPath{};
    QLineEdit *m_path{}, *m_historyFilter{}, *m_reviewFilter{}, *m_question{};
    QLabel *m_status{}, *m_overview{};
    QTableWidget *m_changes{}, *m_history{}, *m_findings{};
    QPlainTextEdit *m_diff{}, *m_answer{}, *m_commit{}, *m_conflict{}, *m_resolution{}, *m_details{}, *m_findingDetails{};
    QTabWidget *m_tabs{};
    QWidget *m_aiTab{};
};
