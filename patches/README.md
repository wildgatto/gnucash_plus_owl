# GnuCash + Owl Retirement Planner — Patch Series

This directory contains five sequential unified diffs targeting `gnucash/gnome/` in the `gnucash_plus_owl` repository:

- `01-engine-math-fixes.patch`
- `02-ui-windows-libsoup-fixes.patch`
- `03-remaining-bug-fixes.patch`
- `04-enhancements-engine.patch`
- `05-enhancements-ui-gtask.patch`

Apply them **in numerical order (01 through 05)**.

---

## 1. Patch Summary

### `01-engine-math-fixes.patch` (`gnucash/gnome/gnc-retirement-engine.cpp`)
- **2026 Federal Tax, LTCG, Standard Deduction & IRMAA Tables:** Updates ordinary brackets (Rev. Proc. 2025-32), LTCG thresholds, standard deductions ($16,100 Single / $32,200 MFJ + senior add-ons), and all 5 Medicare IRMAA tiers ($109k–$500k+ Single / $218k–$750k+ MFJ). Scales IRMAA and senior standard deductions by actual `medicare_adults` rather than assuming both spouses are 65+.
- **Non-Compounding Taxable Cost Basis:** Stops multiplying `bal_basis` by market returns at year-end so embedded capital gains grow realistically rather than freezing at `1 - taxable_basis_pct`.
- **Full Taxable Liquidation Capital Gains Fix:** Tracks `realized_cg` inside `draw_taxable()` at withdrawal time so liquidating the taxable bucket to `$0` no longer zeroes out capital gains for that year.
- **Roth Conversion Headroom & Lookback Fix:** Includes `tips` and `bridge` ordinary income, uses `realized_cg`, and passes `irmaa_lookback` into `tb_before`/`tb_after`.
- **Guardrail, Debt & LTC Shortfall Check:** Compares `net_spend + 1.0 < target_net_spend` so Guyton-Klinger trims do not trigger false shortfalls and uncovered debt/LTC expenses are properly flagged.

### `02-ui-windows-libsoup-fixes.patch` (`gnucash/gnome/gnc-plugin-page-retirement.cpp`)
- **Portable Windows MinGW64 Currency Formatting:** Replaces non-portable POSIX `%'.0f` in `fmt_currency()` and `fmt_table_dollar()` with a portable `fmt_grouped_int()` helper so Linux and Windows MSYS2 builds format thousands separators identically.
- **`GWeakRef` & `GCancellable` Safety for `libsoup` Callbacks:** Replaces raw `priv*` pointers in `AiCallCtx` and `AiStreamCtx` with an RAII-managed `GWeakRef` to the `GncPluginPageRetirement` object, adds `ai_models_cancel` for model-list fetches, and cancels it during `destroy_widget()`.
- **API Key Isolation (`0600` Only):** Restricts `ai_api_key` storage exclusively to `retirement-ai.conf` (`0600`) and scrubs any legacy API key entries from the GnuCash `.gcm` book state file.
- **`.owlplan` Startup Load Order:** Prevents `.gcm` `STATE_GROUP_ACCTS` and `STATE_GROUP_EXCLUDED` blocks from overwriting account bucket overrides and exclusions just loaded from an auto-restored `.owlplan` file.

### `03-remaining-bug-fixes.patch` (`gnc-retirement-engine.cpp`, `gnc-plugin-page-retirement.cpp`)
- **Glide Path in Sequence Stress Tests:** `run_sequence_stress_tests()` now initializes `r_base` and `r_stag` from `glide_path_return_vol()` when `enable_glide_path` is enabled.
- **Historical Backtest Pre-Retirement Indexing:** Counts backward from `start_idx` for pre-retirement years (`((start_idx + i - ret_idx) % kHistCount + kHistCount) % kHistCount`) instead of resetting and replaying crisis years twice.
- **Full UTF-8 Decoding & Gemini Thinking Filter:** `parse_json_string_at()` decodes multi-byte `\uXXXX` escapes (including UTF-16 surrogate pairs) into UTF-8, and `extract_ai_response_text()` skips Gemini 2.5+ chain-of-thought parts marked `"thought": true`.
- **Collision-Free Event Removal:** Stores a hidden original-index column in `event_store` so `on_remove_event_clicked()` removes the exact selected row even when multiple events share the same age and name.

### `04-enhancements-engine.patch` (`gnc-retirement-engine.hpp`, `gnc-retirement-engine.cpp`)
- **Per-Spouse Pre-Tax Ownership & Exact RMDs:** Adds `AccountBuckets::spouse_tax_deferred` so primary and spouse pre-tax balances compound separately, calculate independent RMDs (`rmd_start_age` vs. `spouse_rmd_start_age`), and roll over to the surviving spouse upon first death.
- **ACA Tax-Household Size vs. Covered Adults:** Adds `PlanInput::aca_household_size` (`0` = auto) and `household_size_override` on `compute_aca_premium()`, decoupling FPL household size from the number of pre-65 ACA-covered adults.
- **Pre-59½ 10% Early Withdrawal Penalty & Rule of 55:** Adds `model_early_withdrawal_penalty`, `rule_of_55_eligible`, `spouse_rule_of_55_eligible`, and `YearProjection::early_withdrawal_penalty`. Pre-tax draws prioritize whichever spouse's bucket is penalty-exempt first.
- **Historical CPI-U (1928–2024):** Expands `kHist[]` with annual US CPI-U inflation rates and passes per-year inflation vectors into `simulate_with_returns()`.
- **`.owlplan` / INI Persistence:** Serializes and deserializes all new `PlanInput` fields.

### `05-enhancements-ui-gtask.patch` (`gnc-plugin-page-retirement.cpp`)
- **Account Ownership Column:** Adds an editable `Owner` (`Primary` / `Spouse`) column in Account Mapping to route tax-deferred accounts into `tax_deferred` vs. `spouse_tax_deferred`.
- **Market/Tax UI Controls & Book State Persistence:** Adds spin/checkbox controls for `ACA Household Size (0=auto)`, `Model 10% Pre-59.5 Early Penalty`, and Primary/Spouse `Rule of 55 Exempt (>=55)`.
- **Background `GTask` Solver:** Moves `optimize_plan()`, sequence stress tests, 5×5 sensitivity matrix, 97 historical backtests, and SS break-even calculations off the GTK main thread into `planner_task_worker()`, guarded by `GCancellable` (`plan_cancel`) and `GWeakRef`.

---

## 2. How to Apply the Patches

Run these commands from the root of your local `gnucash_plus_owl` git repository (e.g., `/home/greg/source/gnucash_plus_owl`):

### Step 1: Verify Clean Working Tree & Create a Branch
```bash
cd /home/greg/source/gnucash_plus_owl
git status -s
git checkout -b feat/owl-fixes-and-enhancements
```

### Step 2: Dry-Run All 5 Patches
Use `--ignore-whitespace` so line-ending or indentation differences from Drive sync do not block application:

```bash
for p in \
  patches/01-engine-math-fixes.patch \
  patches/02-ui-windows-libsoup-fixes.patch \
  patches/03-remaining-bug-fixes.patch \
  patches/04-enhancements-engine.patch \
  patches/05-enhancements-ui-gtask.patch; do
  echo "Checking $p..."
  git apply --check --ignore-whitespace "$p" || exit 1
done
```

### Step 3: Apply All 5 Patches in Order
```bash
for p in \
  patches/01-engine-math-fixes.patch \
  patches/02-ui-windows-libsoup-fixes.patch \
  patches/03-remaining-bug-fixes.patch \
  patches/04-enhancements-engine.patch \
  patches/05-enhancements-ui-gtask.patch; do
  echo "Applying $p..."
  git apply --ignore-whitespace "$p" || exit 1
done
```

**Fallback if local edits cause a context mismatch:**
```bash
git apply --ignore-whitespace --3way patches/<patch-file>.patch
# Or with GNU patch:
patch -p1 -l --fuzz=3 < patches/<patch-file>.patch
```

---

## 3. Build & Test (Linux — Fedora / CachyOS)

Always build out-of-source in `build/` with Ninja:

```bash
# Configure (only needed if build/ is not yet initialized)
cmake -B build -G Ninja -DWITH_PYTHON=ON

# Build and run the Retirement Engine GTest suite
ninja -C build test-retirement-engine
ctest --test-dir build -R test-retirement-engine --output-on-failure

# Build full GnuCash
ninja -C build
```

Review the diff before committing:
```bash
git diff --stat
```

Commit when satisfied:
```bash
git add gnucash/gnome/gnc-retirement-engine.hpp \
        gnucash/gnome/gnc-retirement-engine.cpp \
        gnucash/gnome/gnc-plugin-page-retirement.cpp
git commit -m "Owl planner: engine math/2026 tax fixes, MinGW/libsoup safety, and enhancements"
```

---

## 4. Rollback Instructions

### Before Committing (Discard Uncommitted Patch Changes)
```bash
git checkout -- \
  gnucash/gnome/gnc-retirement-engine.hpp \
  gnucash/gnome/gnc-retirement-engine.cpp \
  gnucash/gnome/gnc-plugin-page-retirement.cpp
```

### Reverse a Specific Patch Only
```bash
git apply -R --ignore-whitespace patches/05-enhancements-ui-gtask.patch
```

### After Committing (Switch Back or Revert)
```bash
# Option A: Return to your previous branch without deleting the feature branch
git checkout -

# Option B: Create a revert commit on the current branch
git revert HEAD
```

---

## 5. Windows CI (MSYS2 MinGW64 / Jenkins) Notes

- **Explicit Environment:** Ensure `MSYSTEM=MINGW64` is set in PowerShell / Jenkins build steps before invoking MSYS2 `bash -lc` or `ninja`.
- **Line Endings:** Apply patches inside the Windows workspace using `git apply --ignore-whitespace` (it handles LF-to-CRLF automatically).
- **Currency Formatting:** Patch `02` removes POSIX `%'.0f` usage so `fmt_currency()` and `fmt_table_dollar()` format cleanly under MinGW64 UCRT/MSVCRT without locale-specific printf failures.
- **Packaging:** After `ninja -C build` and `ctest --test-dir build -R test-retirement-engine --output-on-failure` pass on the Windows agent, proceed with your standard `PKGBUILD` / `bundle-gnucash.ps1` packaging step.
