# AI Workflow Automation

Open **AI Workflow Automation** from TitanAI’s sidebar.

## Create and run a workflow

1. In **Builder**, describe an automation and select the folders it can use. You can also start in chat with “Create a workflow to …”. Select **Generate workflow** after choosing resources.
2. Review the result. If Ollama needs more information, update your request or select missing folders and generate again.
3. Drag an action from the palette to the canvas. Select it and choose **Configure** to edit its parameters, prerequisites, output links, condition, or folder collection. A dashed connection identifies a condition source.
4. Open **Workflow settings** to name the workflow, configure its trigger, and set its concurrency and deadline. **Validate** reports invalid inputs and dependency cycles.
5. Use **Run now** to approve a manual execution or **Approve schedule** to arm a saved version. **Save** creates a version with scheduling paused.

For a Git report, add **Git Status** and **Save Markdown Report**. Select the repository and report folders, then link the second action’s Markdown input to the first action’s output. For a backup, choose separate source and destination folders. Templates in **Workflows** provide starting points.

## Actions and integrations

| Action | Existing interface or behavior |
| --- | --- |
| Git Status | Git Assistant reads the selected repository and produces Markdown and a dirty flag. Sensitive-looking paths are excluded. |
| CPU, memory, and disk usage | Read the latest Performance Monitor sample. Disk uses the highest reported volume usage. |
| System Health Report | Formats CPU, memory, and disk readings as Markdown. |
| Project Architecture Report | Uses Project Scanner and Project Analyzer to create an architecture report. |
| Folder Organization Preview | Uses File Organizer categories to count files in a folder. |
| Kernel Version | Runs the fixed uname diagnostic through Terminal Assistant and exposes its exit code. |
| Check File or Folder | Tests a named entry inside the selected folder without following symlinks. |
| Check Directory | Checks a selected folder. A missing or changed root can fail validation before execution. |
| Back Up Directory | Copies regular files into a new private directory. Skips symlinks, special files, other devices, and known credential filenames. |
| Save Markdown Report | Creates a new private Markdown file with a unique filename. |
| Launch Application | Uses the existing launcher to start a trusted desktop entry without extra arguments. |
| Local Notification | Posts a message through TitanAI’s desktop notification or status bar integration. |

The workflow registry exposes the actions above. Additional terminal commands, Git mutations, and window manipulation remain available in their existing TitanAI interfaces. Ollama is used for planning. Workflow outputs stay outside the planner.

## Conditions, iteration, and failures

A condition can test prerequisite success or failure, check a Boolean output, or compare a numeric output to a threshold. Add two downstream steps with complementary conditions to create branches. A required step failure fails the run. The failure policy can continue independent branches and failure handlers, stop pending work, or pause for intervention. Enable **Allow this step to fail** for optional steps. Eligible read adapters can retry errors they classify as transient.

A step can repeat over up to 20 approved folders and publish the final iteration’s output. Independent read actions can execute concurrently. Actions that change local state run exclusively across workflow runs. Workflows can contain up to 64 steps. Settings control concurrent workflows, concurrent actions, history retention, and completion notifications.

## Schedules and history

TitanAI supports manual, once, daily, weekly, monthly, fixed interval, and performance threshold triggers. Weekly schedules follow the start date’s weekday. Monthly schedules use the closest valid day in shorter months. Threshold triggers fire once per sustained excursion using Performance Monitor samples.

TitanAI must be running to execute schedules. It checks time-based schedules every five seconds and considers the latest occurrence within the preceding five minutes. Earlier occurrences are missed. A persisted occurrence marker prevents repeat dispatch on later ticks or after a restart. Capacity errors appear in the scheduler status. One TitanAI process owns the scheduler and execution journal per settings profile.

An Arch Linux systemd user service could host a future headless runner. This implementation uses in-session Qt timers and does not install a service.

Use **Executions** to inspect progress, pause or resume between actions, cancel a run, or view completed and failed steps. The deadline continues during a pause. **Stop all workflows** cancels active runs and disarms schedules. The history records the version, timestamps, approval digest, step states, attempts, and bounded output metadata. Runs left in the journal by a shutdown are marked interrupted on the next launch. Inspect their side effects before running them again. An interrupted backup can leave a private folder starting with **.titan-incomplete-** in the destination.

## Import, export, and versions

Export writes schema-versioned JSON. Imported definitions are validated, assigned a new ID, and opened with scheduling paused. Approvals remain local. **Versions** opens a prior revision as an editable draft. Save creates a new version. **Duplicate** copies a saved workflow into a draft with a new ID. Use **Templates** to save a validated workflow as a reusable template with its folder and application selections cleared.

## Security and troubleshooting

The engine validates each start and binds approval to a SHA-256 digest of the complete definition. Ollama may refer to folders selected by the user. Output links cannot supply directory values. Before dispatch, the engine checks canonical directory paths. Backup and report adapters use no-follow file descriptors and exclusive creation. Recognized credential strings are rejected in text inputs and outputs. Keep credentials out of workflow descriptions and reports.

If validation fails, check required parameters, dependency links, and the selected folder paths. If a metric is missing, check that Performance Monitor is running. If planning fails, check the active Ollama model and try a more specific request.

## Developer notes

WorkflowEngine depends on Qt Core and executes registry handlers in its bounded worker pool. WorkflowScheduler owns persistence, the execution journal, and triggers. AIWorkflowPlanner uses the shared Ollama completion implementation. WorkflowPage integrates the engine and Performance Monitor signals with Qt Widgets. Declare input and output types, risk, timeouts, and retry policy when adding an adapter. Check cancellation before committing side effects. Register a migration decoder before changing the persisted schema number. Run the headless suite with **ctest --test-dir build -R titanai_workflow_tests --output-on-failure**.
