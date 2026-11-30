# Active Session Handoff
- **Goal:** Configure GnuCash / `gnucash_plus_owl` build and ledger automation workflows.
- **Current Status:** Initialized `AGENTS.md`, `STATE.md`, and `HANDOFF.md` repo scaffolding; no uncommitted code changes yet.
- **Decisions & Rejected Paths:**
  - Use out-of-source CMake + Ninja builds on Linux and MSYS2 MinGW64 (`PKGBUILD` + `bundle-gnucash.ps1`) on the Windows Jenkins agent.
  - Default all Python ledger scripts to `readonly=True` and enforce `.LCK` lockfile + timestamped backup checks before any write.
- **Modified Files:** `AGENTS.md`, `STATE.md`, `HANDOFF.md`
- **Exact Next Step:** Inspect current `git status -s` and `STATE.md` to confirm the active target (`gnucash_plus_owl` feature, CMake build, or Jenkins pipeline) before editing.
