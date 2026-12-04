#pragma once

#include "notification_store.hpp"
#include "llm/ollama_client.hpp"

#include <QElapsedTimer>
#include <QHash>
#include <QSettings>
#include <QSet>
#include <QThreadPool>
#include <QTimer>

#include <optional>

namespace SmartNotifications {

struct Rule {
    bool collect{true}, mute{};
    int category{-1}, priority{-1};
};

class NotificationClassifier {
public:
    static std::optional<Notification> normalize(Notification event, const Rule &rule);
};

class FocusModeManager : public QObject {
    Q_OBJECT
public:
    explicit FocusModeManager(QObject *parent = nullptr);
    bool active() const { return m_timer.isActive(); }
    void start(int minutes, bool allowCritical);
    void end();
    bool defers(Priority priority) const;
    int remainingMinutes() const;
    QDateTime startedAt() const { return m_started; }
signals:
    void stateChanged(bool active);
    void digestReady(int deferred);
private:
    friend class NotificationManager;
    QTimer m_timer;
    QDateTime m_started;
    bool m_allowCritical{};
    int m_deferred{};
};

class NotificationManager : public QObject {
    Q_OBJECT
public:
    explicit NotificationManager(QObject *parent = nullptr, QString directory = {});
    ~NotificationManager() override;
    bool publish(Notification notification);
    QList<Notification> records(const Filter &filter = {}) const;
    Rule rule(Source source) const;
    void setRule(Source source, Rule rule);
    void setRetention(int days, int limit);
    int retentionDays() const { return m_days; }
    int historyLimit() const { return m_limit; }
    bool collectionEnabled() const { return m_enabled; }
    void setCollectionEnabled(bool enabled);
    QStringList authorizedUnits() const { return m_units; }
    void setAuthorizedUnits(QStringList units);
    static QStringList validUnits(const QStringList &units);
    void flags(const QString &id, bool read, bool dismissed);
    void remove(const QString &id);
    void clear();
    quint64 revision() const { return m_revision; }
    int dropped() const { return m_dropped; }
    QString error() const { return m_error; }
    FocusModeManager &focus() { return m_focus; }
    static QString triggerKind(const Notification &record);
signals:
    void changed();
    void settingsChanged();
    void popupRequested(const QString &title, const QString &body);
    void workflowEvent(const QString &id, const QString &kind);
private:
    using Operation = std::function<bool(NotificationStore &)>;
    void flush();
    void queue(Operation operation);
    void recordDrop();
    QString m_directory;
    QSettings m_settings{QStringLiteral("TitanAI"), QStringLiteral("TitanAI")};
    QThreadPool m_pool;
    QTimer m_flushTimer, m_retentionTimer;
    QElapsedTimer m_clock;
    FocusModeManager m_focus;
    QList<Notification> m_records, m_batch;
    QList<Operation> m_operations;
    QHash<int, QList<qint64>> m_rates;
    QHash<int, qint64> m_popups;
    QStringList m_units, m_recentIds;
    QSet<QString> m_seen;
    QString m_error;
    bool m_busy{}, m_enabled{true};
    int m_days{30}, m_limit{2000}, m_dropped{};
    quint64 m_revision{};
};

struct Summary {
    QString text;
    QStringList references;
};

class NotificationSummarizer : public QObject {
    Q_OBJECT
public:
    using Completion = std::function<void(const Summary &)>;
    explicit NotificationSummarizer(QObject *parent = nullptr, QNetworkAccessManager *transport = nullptr);
    static Filter interpret(const QString &request);
    static Summary digest(const QList<Notification> &records, const QStringList &attention = {});
    static QStringList parseAttention(const QString &response, const QStringList &allowed);
    void summarize(const QList<Notification> &records, const QString &model, Completion completion);
    void cancel();
private:
    OllamaClient m_client;
    QPointer<QNetworkAccessManager> m_transport;
    QPointer<QNetworkReply> m_reply;
    quint64 m_generation{};
};
}
