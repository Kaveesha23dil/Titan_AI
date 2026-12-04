# Personal AI Memory

Open **AI Memory** in the sidebar and turn on memory storage in **Settings**. Storage and automatic suggestions start disabled. You can turn off retrieval independently and still inspect, export, or delete existing notes.

To save a preference, type “Remember that I prefer VS Code” in chat. Review the draft, give it a stable topic such as **Preferred editor**, choose its scope, and select **Approve and save**. Use the same topic when looking for a preference to update. Duplicate topics or matching content in the same category and scope are rejected. Update the existing record to replace it. Chat requests such as “Forget my previous editor” open the explorer so you can identify the exact note before deleting it.

## Scopes and lifecycle

| Scope | Available to chat |
| --- | --- |
| Global | Whenever retrieval is enabled |
| Project | When its registered Project Analyzer project is active |
| Conversation | Only in the matching TitanAI chat session |
| Workflow | When its saved workflow is explicitly selected through **Chat workflow** in AI Memory |

Categories include user preferences, project memories, conversation memories, workflow memories, and temporary context. Temporary context requires an expiration and a conversation scope. Expired rows are excluded from retrieval and can be removed with **Clear records**. The explorer shows provenance, approval status, and creation dates. Storage and recall never modify projects, repositories, commands, or schedules.

Suggested memory extraction is opt-in and samples new eligible chat messages. It does not scan earlier chat history. Suggestions are unverified drafts. Review and approve them, dismiss them, or suppress future suggestions in that category. Deleting records disables suggestions until you re-enable them.

## Retrieval and privacy

TitanAI combines scoped keyword matching and optional semantic similarity using the existing local Ollama embedding client and its **nomic-embed-text** model. Keyword retrieval remains available when that embedding model is missing. Results use topic and content matches, semantic relevance, scope, and recency. Chat receives at most eight notes and a bounded JSON context. TitanAI displays the memory topics used. Memory-backed answers and note contents are kept out of saved chat history and subsequent model turns. An ordinary user question can still be recorded in TitanAI’s separate conversation history.

Notes can inform normal chat and knowledge-base answers. The agent independently routes Git Assistant, Desktop Automation, Terminal Assistant, and Workflow Builder requests before retrieving memory. These tool-specific prompts currently use their existing context and authorization policies.

Credentials detected by the validator are rejected. Recognized sensitive content requires an explicit opt-in and stays available for manual inspection. Retrieval, embedding, and suggestion extraction exclude sensitive notes. Review detector coverage and note content before saving. TitanAI uses its fixed loopback Ollama endpoints for embeddings and memory-assisted answers. Memory contents never grant tool permissions.

## Storage, export, and deletion

The SQLite database is **personal-memory/memory.sqlite** under TitanAI’s Qt application-local data directory. On a typical Arch Linux installation this is **~/.local/share/TitanAI/personal-memory/memory.sqlite**. AI Memory settings display the actual path. The directory is private and the database is mode 0600. Qt’s QSQLITE driver must be installed.

Writes use prepared SQL, versioned schema migrations, transactions where needed, and revision checks. Embeddings live with the original records and are cleared on edit or removed on deletion. SQLite secure deletion is enabled. The database and explicit JSON exports are unencrypted. Exports contain approved records without their embeddings and are written with owner-only permissions. Imports require local review and individual approval.

Files copied elsewhere, old chat transcripts, operating system snapshots, external backups, and Ollama server logs are independent of this database. Manage those copies separately. Edits replace the prior note. Expiration and deletion are supported. Archival and revision history remain future work.

## Developer notes

MemoryStore owns a connection on its calling thread. MemoryManager queues bounded database work on one worker thread and performs Ollama requests asynchronously. Registry IDs are supplied by the existing project, workflow, and chat components. Run the headless fixtures with **ctest --test-dir build -R titanai_memory_tests --output-on-failure**.
