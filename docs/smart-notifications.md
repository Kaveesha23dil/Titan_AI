# Smart Notifications

Open **Smart Notifications** in TitanAI to review collected events. The inbox shows source, category, priority, time, and read state. Search titles and retained content, filter by source or dates, and select a row for details. Dismissed records stay in the local database until deleted or expired. The **Include dismissed** filter and **Dismiss / restore** action can bring them back into view.

## Sources and compatibility

| Source | Stored event |
| --- | --- |
| Performance Monitor | Emitted performance warnings |
| Workflow Automation | Confirmed execution results and workflow notices |
| Git Assistant | Results of approved repository operations, with operation type |
| Project Analyzer | Completed analysis and unavailable project scans |
| Calendar | Reminder metadata, with event contents excluded from the inbox |
| Ollama Model Manager | Model unavailability |
| Desktop Automation | Workflow result metadata |
| Terminal Assistant | Command completion status, without command text or output |
| Package Updates | Update counts from periodic TitanAI checks |
| systemd user manager | Failed, timed-out, and dependency-failed jobs for individually authorized user service units |

Internal collection works on GNOME, KDE Plasma, Xfce, and other desktops while TitanAI is running. Tray delivery depends on the session, and TitanAI can show an in-app status message when the tray is unavailable.

- **Level 1** uses TitanAI events. No desktop history permission is needed.
- **Level 2** includes the active, authorized systemd user manager integration. In **Settings**, enter exact service unit names and enable **systemd user services**. TitanAI subscribes on the session bus and filters job results by the allowlist. Service history, logs, job command lines, and system-manager events are outside this integration.
- **Level 3** desktop notification history is unavailable. Media, chat, email, and other applications’ desktop notifications are outside the inbox.

The page reports session D-Bus, notification server capabilities, and Notification portal version when those interfaces respond. The standard interfaces cover notification delivery and app-owned notification operations. TitanAI performs capability probes and leaves the desktop notification server and desktop-wide Do Not Disturb settings under the desktop’s control. [Freedesktop Notifications specification](https://specifications.freedesktop.org/notification/latest/index.html) [Notification portal reference](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Notification.html) [systemd user manager D-Bus API](https://www.freedesktop.org/software/systemd/man/latest/org.freedesktop.systemd1.html)

## Summary, Focus Mode, and workflows

Try “Summarize my unread notifications” or “Which workflows failed today?” in TitanAI chat. The dedicated Summary tab supports unread, today, priority, common source filters, and quoted search phrases. **Summarize inbox filter** uses the full inbox filter, including its date range. Counts come from SQLite records. Related events within a 15-minute window are grouped while each occurrence remains in the inbox. On demand, local Ollama ranks a bounded list of event metadata and selects existing references for review. TitanAI generates counts and reference labels deterministically and falls back to a local digest when Ollama is unavailable. Activate a reference to open its inbox record.

**Start Focus** defers TitanAI pop-ups and calendar banners for a selected duration. You can allow critical pop-ups while focus is active. **End Focus** reports the number deferred and prepares a digest of deferred inbox records. Use **Review deferred** to inspect individual records.

In the Workflow Builder, select **Notification event** as the trigger, choose **Performance warning**, **Workflow failure**, or **Git operation result**, then review and approve the schedule. The scheduler matches trusted event metadata from enabled internal sources. External events, sensitive records, and results of notification-triggered runs are excluded. Approval remains bound to the saved workflow version. The scheduler records recent event IDs, throttles notification-trigger dispatch globally to one batch per 30 seconds and per workflow to one run per five minutes, and limits each event to two workflows. A notification supplies no action parameters or command text.

## Privacy, retention, and failure behavior

Collection is configurable globally and per source, and source popup muting is separate from inbox collection. External collection starts disabled. Calendar payloads and recognized credential-like content are replaced with metadata. The summary model receives event IDs, severity, source, and counts. Notification text stays out of the Ollama request. Data stays local with no synchronization.

TitanAI stores **notifications/inbox.sqlite** under its Qt application-local data directory, ordinarily **~/.local/share/TitanAI** on Arch Linux. The directory is mode 0700 and the database is mode 0600. The inbox uses secure SQLite deletion and contains no separate search index. Deleting or clearing records invalidates the displayed summary. Backups and desktop-side records are separate copies. Retention defaults to 30 days and 2,000 records. Startup, event batches, and hourly cleanup enforce the limits.

Bounded collection queues, source limits, and popup cooldowns protect the application from floods. The inbox discloses events dropped by those limits or failed persistence. It reflects collection while TitanAI is running, subject to settings and source availability.

## Development and testing

NotificationManager validates, classifies, and dispatches permitted events. NotificationStore runs batched SQLite operations on a worker. NotificationCapabilityDetector uses bounded asynchronous session D-Bus probes. SystemdUserSource implements the pluggable collection interface. NotificationSummarizer validates selected IDs against the input set. Run the Qt fixtures with **ctest --test-dir build -R titanai_notification_tests --output-on-failure**. They cover an offscreen inbox and mocked Ollama responses.
