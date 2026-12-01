# Active Session Handoff

- **Project:** `gnucash_plus_owl` (`gnucash/gnome/`)
- **Goal:** Apply bug fixes and high-impact enhancements to the Owl-inspired retirement planner engine and GTK UI, then compile, test, and merge.
- **Current Status:** All bug fixes and enhancements have been applied cleanly via `patches/apply_owl_updates.py`. `ninja -C build test-retirement-engine` and `ctest --test-dir build -R test-retirement-engine` passed (`1/1` in `0.07s`). Full GnuCash UI build (`ninja -C build`) and branch merge are next.

## Completed Changes

### Bug Fixes Applied
- **2026 Federal Tax, LTCG, Standard Deduction & IRMAA Tables:** Updated to 2026 IRS/CMS figures (Rev. Proc. 2025-32), added the 5th IRMAA tier, and scaled senior deductions/IRMAA by actual `medicare_adults`.
- **Taxable Cost Basis & Full Liquidation:** Stopped compounding `bal_basis` with market returns; tracked `realized_cg` inside `draw_taxable()` so full taxable liquidation no longer zeroes out capital gains.
- **Roth Conversion Headroom:** Included `tips` and `bridge` ordinary income, used `realized_cg`, and passed `irmaa_lookback` into `tb_before`/`tb_after`.
- **Shortfall Check:** Compared `net_spend + 1.0 < target_net_spend` so Guyton-Klinger trims do not falsely flag shortfalls and uncovered debt/LTC costs are caught.
- **Stress & Historical Backtests:** Respected `enable_glide_path` in `run_sequence_stress_tests()` and fixed pre-retirement backward indexing in `run_historical_backtests()`.
- **AI JSON Parsing:** Added full UTF-8 decoding (including surrogate pairs) in `parse_json_string_at()` and filtered Gemini 2.5+ `"thought": true` parts in `extract_ai_response_text()`.
- **Windows MinGW64 & GTK Safety:** Replaced POSIX `%'.0f` with portable `fmt_grouped_int()`; converted `libsoup` async contexts (`AiCallCtx`, `AiStreamCtx`) to `GWeakRef` + `GCancellable` (`ai_models_cancel`); restricted API keys to `0600` `retirement-ai.conf` and scrubbed them from `.gcm`; prevented `.gcm` from overwriting auto-loaded `.owlplan` account overrides; fixed event removal collisions using a hidden index column.

### Enhancements Applied
- **Per-Spouse Pre-Tax Ownership & Exact RMDs:** Added `AccountBuckets::spouse_tax_deferred` and an editable `Owner` (`Primary` / `Spouse`) column in Account Mapping.
- **ACA Household Size Override:** Added `PlanInput::aca_household_size` (`0` = auto) to decouple FPL household size from pre-65 covered adults.
- **Pre-59½ Early Withdrawal Penalty & Rule of 55:** Added `model_early_withdrawal_penalty`, `rule_of_55_eligible`, `spouse_rule_of_55_eligible`, and `YearProjection::early_withdrawal_penalty`.
- **Historical CPI-U (1928–2024):** Added annual US CPI-U inflation rates to `kHist[]` and per-year inflation vectors to `simulate_with_returns()`.
- **Background `GTask` Solver:** Offloaded `optimize_plan()`, stress tests, sensitivity matrix, historical backtests, and SS break-even calculations to `planner_task_worker()` with `GCancellable` (`plan_cancel`) and `GWeakRef`.

## Modified Files
- `gnucash/gnome/gnc-retirement-engine.hpp`
- `gnucash/gnome/gnc-retirement-engine.cpp`
- `gnucash/gnome/gnc-plugin-page-retirement.cpp`

## Drive Artifacts (`source/gnucash_plus_owl/patches/`)
- `01-engine-math-fixes.patch` through `05-enhancements-ui-gtask.patch`
- `apply_owl_updates.py` (used for final clean application)
- `README.md`

## Exact Next Steps
1. Run `ninja -C build` to compile the full GnuCash target (including `gnc-plugin-page-retirement.cpp`).
2. Smoke-test **Tools -> Retirement Planner (Owl)** against a temporary copy of `greg-tam.gnucash` (verify `GTask` responsiveness, Account Mapping `Owner` column, and Market/Tax controls).
3. Exclude `patches/` from Git (`echo "patches/" >> .git/info/exclude`), commit changes on the feature branch, and merge into the target branch.
4. Verify compilation under Windows MSYS2 `MINGW64` / Jenkins CI.

## Deferred Follow-Ups
- Persist the Account Mapping `Owner` (`Primary`/`Spouse`) flag into `.owlplan` and `.gcm`.
- Add unit tests in `gnucash/gnome/test/gtest-retirement-engine.cpp` for the new fixes and enhancements.
- Audit `gnucash/gnome/gnc-plugin-page-estate.cpp` for `libsoup` lifetime and MinGW64 formatting issues.