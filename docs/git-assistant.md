# AI Git Assistant development guide

## Integration

The Agent owns one Git Assistant and shares its existing Ollama client with it. Git Assistant completions use per-request callbacks, so their responses and cancellation are independent of chat and legacy tool completions. The Assistant posts bounded Git work to a single-worker Qt thread pool. The Git Assistant QWidget consumes snapshots and documents and displays mutation previews. Qt settings store recent repositories and an activity log containing action names, UTC timestamps, and success or failure.

The Agent routes common Git requests to this service, including status, commit preparation, review, branch comparison, conflict explanation, and history. When no Git checkout is selected, it can discover a Git checkout from the active Project Analyzer project or Developer Hub project directory. The Git page also works without Project Analyzer. All Git operations go through the typed repository API.

## Write path

1. The page submits a typed operation with explicit paths, branch names, or an edited message.
2. The repository inspects local configuration and checks the operation against the current checkout. It returns an exact preview and a SHA-256 fingerprint of the operation and repository evidence.
3. The page shows the preview in a modal confirmation dialog. Approval is single-use.
4. The repository recomputes the fingerprint before applying the operation. Changes to the index, refs, relevant working-tree content, or configuration require a new preview.
5. The Assistant records the operation outcome and refreshes status.

Git executes using the system executable, explicit argument lists, a fixed checkout path, and a limited environment. Git settings that can invoke hooks, signing, text conversion, diff drivers, filters, and filesystem monitoring are disabled or rejected. System and global configuration are skipped. Configure the commit identity in the repository if necessary.

Checkout requires a clean tree and preserves ignored files. Conflict saves back up the original alongside the file with the suffix `.titanai-conflict-backup`. TitanAI leaves the conflict index unresolved so the user can evaluate the file and finish the merge or rebase with their Git tools.

Approved fetch uses anonymous HTTPS without redirects or credential helpers. It downloads a verified advertised branch tip and updates one remote-tracking ref using an expected-old check and a fast-forward check. Pull advances the current branch only by fast-forward and preserves ignored files. Push sends the approved commit to one explicit branch without force. Authenticated HTTPS, SSH, and force updates are outside the supported execution policy.

## Evidence and limitations

Status and patches are bounded. Select an individual file when a repository diff exceeds the display limit. AI evidence is further restricted to bounded text. Sensitive filenames, recognizable secret patterns, binary data, and ambiguous quoted paths can exclude a patch. These checks are heuristic. The commit path rejects excluded staged evidence and partially staged paths require separate handling before restaging in TitanAI.

Repo content and metadata are presented to the model as data. Model output cannot invoke Git. Code-review findings must match an added line at the returned path and line number and are still marked **Needs review**. Git history prompts exclude author names and use a bounded page of commit metadata. PR drafts mark testing as unverified unless TitanAI has actual test execution evidence. Conflict proposals are full-file text suggestions offered only for bounded three-way evidence. Review the diff before applying any suggestion.

Linked worktrees, bare repositories, and linked object stores are unsupported. Local operations are serialized inside TitanAI. Git uses its normal write locks, but callers should avoid editing the same checkout from another process while a write is under way.

## Verification

```sh
cmake -S . -B build -G Ninja
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
```

Run `ctest --test-dir build -R titanai_git_assistant_tests --output-on-failure` for the Git suite. Fixtures use temporary repositories and a test Git process for timeout and cancellation coverage.
