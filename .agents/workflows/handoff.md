---
description: Save current task progress, uncommitted state, and exact next step to HANDOFF.md and STATE.md for seamless switching across agents or chats.
---
# Save Session Handoff

1. Run `git status -s`, `git diff --stat`, and `git branch --show-current` to inspect uncommitted edits and active branch state.
2. Overwrite `HANDOFF.md` in the repository root (keep strictly under 40 lines) using this exact structure:
   ```markdown
   # Active Session Handoff
   - **Goal:** [1-sentence objective of the current task]
   - **Current Status:** [Branch, what works, and what is currently uncommitted or failing]
   - **Decisions & Rejected Paths:** [Key constraints or approaches already tried and rejected]
   - **Modified Files:** [Comma-separated list of modified/untracked files]
   - **Exact Next Step:** [Single concrete command or edit for the incoming agent to run first]
   ```
3. If completed behavior or architecture changed during this session, prepend a 1-line dated summary (`- YYYY-MM-DD: ...`) to `STATE.md` (keeping at most the 15 newest entries).
4. Ensure no `.env` values, API keys, passwords, or real financial account numbers/GUIDs/balances are written to `HANDOFF.md` or `STATE.md`.
5. Reply with a concise 3-line summary confirming `HANDOFF.md` is ready for the next chat or agent.
