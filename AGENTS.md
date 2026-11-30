# GnuCash & `gnucash_plus_owl` Project Rules

## Project Context & Architecture
- **Book & Data:** Personal finance, banking, credit cards, and investment portfolio tracking (`greg-tam.gnucash`, double-entry accounting, XML gzipped or SQLite backend) with `gnucash_plus_owl` extensions/tooling.
- **Build Environments:**
  - **Linux (Fedora / CachyOS):** Source compilation via CMake + Ninja (`cmake -G Ninja -DWITH_PYTHON=ON ...`) and local custom builds.
  - **Windows CI (Proxmox VM + Jenkins):** MSYS2 MinGW64 toolchain (`setup-mingw64.ps1`, `jhbuild`, `PKGBUILD` with `Ninja`, and `bundle-gnucash.ps1` for packaging).
- **Language Stack:** C / C++ (GLib, GTK3, GObject, SWIG bindings), Scheme (Guile reports/extensions), Python (`gnucash` SWIG bindings / `piecash` for read-only analysis), and PowerShell/Bash build scripts.

## Session Cold-Start & Handoff Protocol
1. **On Session Start:** Read `HANDOFF.md` (if present), `STATE.md`, and run `git status -s && git log -n 5 --oneline` before proposing edits or running builds.
2. **On Handoff (`/handoff`):** Overwrite `HANDOFF.md` (under 40 lines) with the current goal, uncommitted changes, rejected approaches, and the exact next step, and prepend a 1-line dated summary to `STATE.md` (keep max 15 entries).

## Critical Data Safety & Ledger Integrity Rules
1. **NEVER modify live `.gnucash` ledger files directly without creating a timestamped backup first** (`cp book.gnucash book.gnucash.bak.$(date +%Y%m%d%H%M%S)`).
2. **Respect `.LCK` lock files:** Never open, write, or automate edits against a GnuCash book while a `.LCK` file exists (indicates an active GUI session).
3. **Preserve Double-Entry Invariants:** Every transaction must balance to exact rational fractions (`num/denom`); never route balancing entries into `Orphan-USD` or `Imbalance-USD` unless explicitly testing raw imports.
4. **Protect Financial Privacy:** Never print, log, or commit real account numbers, GUIDs, balances, or transaction descriptions from `greg-tam.gnucash` or `.log` files into public repos, docs, or commit messages.

## Build & Coding Conventions
- **Linux Builds:** Always configure out-of-source (`build/`) using `Ninja`; keep GLib/GTK memory management (`g_free`, `g_object_unref`) leak-free.
- **Windows / Jenkins Builds:** Keep MSYS2 environment variables (`MSYSTEM=MINGW64`) explicit in PowerShell steps; verify `PKGBUILD` patches apply cleanly against upstream GnuCash (`stable` vs `future` branches).
- **Python / Reporting Scripts:** Open books with `readonly=True` by default for reporting/query tasks; require an explicit `--write` flag and backup check for any mutation script.
