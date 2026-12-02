# Application State & Recent Changes

## Active Focus
- GnuCash source compilation and `gnucash_plus_owl` extensions (Phase 1, Phase 2, and Phase 3 Investment, Flex Budget & What-If Forecast features complete; Windows Jenkins CI sync skipped).

## Recent Changes (Newest First)
- 2026-12-02: Implemented Net Worth & Cashflow Forecasting ("What-If" Scenario Sandbox) (`gnc-forecast-engine.{hpp,cpp}`, `gnc-plugin-page-forecast.{h,cpp}`, `gtest-forecast-engine.cpp`) and wired into Tools menu.
- 2026-12-02: Implemented Phase 3 Flex & Rollover Budgeting (`gnc-flex-budget-engine.{hpp,cpp}`, `gnc-plugin-page-flex-budget.{h,cpp}`, `gtest-flex-budget-engine.cpp`) and wired into Tools menu.
- 2026-12-02: Implemented Phase 3 Investment Allocation, Fee Drag & Tax-Lot Dashboard (`gnc-investment-engine.{hpp,cpp}`, `gnc-plugin-page-investment.{h,cpp}`, `gtest-investment-engine.cpp`) and wired into Tools menu.
- 2026-12-02: Added Help (F1) buttons, tabbed help dialogs, and F1 hooks to Home Dashboard and Smart Rules pages; deduplicated `gnc-plugin-retirement.ui` Tools menu entries.
- 2026-12-02: Added Smart Rules Engine (`gnc-smart-rules-engine.{hpp,cpp}`, `gnc-plugin-page-smart-rules.{h,cpp}`, `gtest-smart-rules-engine.cpp`) with Tier-1 QFX import hook and optional local Ollama structured-output batch categorizer.
- 2026-12-02: Added Unified Home Dashboard, Cairo Cashflow Sankey, 12-Mo Net Worth Trend, MoM Spending Variance, Subscription/Bill Radar, and 90-day Safe-to-Spend Calendar (`gnc-dashboard-engine.{hpp,cpp}`, `gnc-plugin-page-dashboard.{h,cpp}`, `gtest-dashboard-engine.cpp`).
- 2026-12-02: Completed Phase 1C/1D — extracted shared `OwlAiClient` (`gnc-owl-ai-client.{hpp,cpp}`), migrated Retirement & Estate pages to RAII state structs, and replaced hand-rolled JSON parsing in `gnc-retirement-engine.cpp` with `nlohmann/json`.
- 2026-12-02: Completed Phase 1A/1B — added cancellable 60s timeout to `GncFQQuoteSource` (`gnc-quotes.{hpp,cpp}`) and moved `libofx_proc_file()` + transaction matching off the GTK main thread (`gnc-ofx-import.cpp`).
- 2026-11-29: Initialized `AGENTS.md`, `HANDOFF.md`, and `STATE.md` session continuity scaffolding.
