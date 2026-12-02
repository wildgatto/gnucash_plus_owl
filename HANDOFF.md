# Active Session Handoff
- **Goal:** Modernize `gnucash_plus_owl` (Phase 1 legacy stability/modularization, Phase 2 Home Dashboard/Sankey/Bill Radar/Smart Rules, and Phase 3 Investment Allocation/Fee/Tax-Lot Dashboard + Flex & Rollover Budgeting).
- **Current Status:** Phase 1, Phase 2, and Phase 3 (Investment Allocation/Fee/Tax-Lot Dashboard and Flex & Rollover Budgeting) are implemented, compiled cleanly via `ninja -C build`, committed on `stable` (`5de6a03e4d`), and passing `ctest` (6/6: `test-retirement-engine`, `test-smart-rules-engine`, `test-dashboard-engine`, `test-investment-engine`, `test-flex-budget-engine`, `test-investment-lots`). Windows Jenkins CI sync was skipped.
- **Decisions & Rejected Paths:**
  - Keep `GncQuoteSource::get_quotes(const std::string&) const` untouched and add `get_quotes_cancellable(...)` to avoid breaking mock tests.
  - Use `nlohmann/json` (`nlohmann-json-devel` on Fedora) for AI JSON parsing, Smart Rules, and Flex Budget persistence (`flex-budget.json`).
  - Synthesize FIFO tax lots from splits (`compute_fifo_lots_from_splits`) when an investment account has no explicit `GNCLot`s.
  - Skip Windows Jenkins `nlohmann-json` CI sync for now.
- **Modified/Added Files (Phase 3):** `gnucash/gnome/gnc-investment-engine.{hpp,cpp}`, `gnucash/gnome/gnc-plugin-page-investment.{h,cpp}`, `gnucash/gnome/test/gtest-investment-engine.cpp`, `gnucash/gnome/gnc-flex-budget-engine.{hpp,cpp}`, `gnucash/gnome/gnc-plugin-page-flex-budget.{h,cpp}`, `gnucash/gnome/test/gtest-flex-budget-engine.cpp`, `gnucash/gnome/gnc-plugin-retirement.c`, `gnucash/ui/gnc-plugin-retirement.ui`, `gnucash/gnome/CMakeLists.txt`, `gnucash/gnome/test/CMakeLists.txt`.
- **Exact Next Step:** Launch `./build/bin/gnucash` to interactively test **Investments, Fees & Tax-Lots…** and **Flex & Rollover Budgeting…** in the **Tools** menu, or start a new feature/phase.
