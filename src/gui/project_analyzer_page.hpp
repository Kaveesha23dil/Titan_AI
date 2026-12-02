#pragma once

#include "project_analyzer/project_analyzer.hpp"

#include <QWidget>

class QComboBox;
class QGraphicsScene;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;
class QTableWidget;
class QTextBrowser;
class QTreeWidget;
class QTreeWidgetItem;

class ProjectAnalyzerPage : public QWidget {
    Q_OBJECT
public:
    explicit ProjectAnalyzerPage(ProjectAnalysis::ProjectAnalyzer &analyzer, QWidget *parent = nullptr);
    void setModel(const QString &model, bool ready);

private:
    void refresh();
    void populateExplorer();
    void filterTree();
    void showFile(const QString &path, int first = 0, int last = 0);
    void ask(const QString &question, bool selection = false);
    void showAnswer(const ProjectAnalysis::Answer &answer);
    void drawArchitecture();
    void settings();
    void exportReport();
    void exportDiagram();
    void registerPath(const QString &path);

    ProjectAnalysis::ProjectAnalyzer &m_analyzer;
    std::shared_ptr<const ProjectAnalysis::Inventory> m_rendered;
    QString m_projectId, m_model, m_selected;
    bool m_ready{};
    ProjectAnalysis::Answer m_answer;

    QComboBox *m_projects{}, *m_mode{}, *m_graphMode{};
    QLineEdit *m_path{}, *m_filter{}, *m_findingFilter{}, *m_question{};
    QLabel *m_status{}, *m_overview{}, *m_metadata{};
    QTreeWidget *m_tree{};
    QPlainTextEdit *m_preview{}, *m_summary{};
    QTableWidget *m_findings{}, *m_dependencies{}, *m_relationships{};
    QTextBrowser *m_chat{};
    QGraphicsScene *m_scene{};
    QTabWidget *m_tabs{};
    QWidget *m_files{}, *m_qa{};
};
