#!/usr/bin/env python3
"""
apply_owl_updates.py — Atomic, indentation-preserving updater for gnucash_plus_owl.

Applies all bug fixes (Patches 01-03) and high-impact enhancements (Patches 04-05)
to:
  - gnucash/gnome/gnc-retirement-engine.hpp
  - gnucash/gnome/gnc-retirement-engine.cpp
  - gnucash/gnome/gnc-plugin-page-retirement.cpp

Usage:
  python3 patches/apply_owl_updates.py --dry-run
  python3 patches/apply_owl_updates.py
"""

import argparse
import re
import sys
from pathlib import Path


def norm_line(s: str) -> str:
    """Normalize whitespace for resilient matching across indentation/spacing styles."""
    return re.sub(r"\s+", " ", s.strip())


def detect_indent(line: str) -> str:
    m = re.match(r"^([ \t]*)", line)
    return m.group(1) if m else ""


def reindent_block(block: str, base_indent: str) -> list[str]:
    """Re-indent a multiline replacement string relative to base_indent."""
    raw_lines = block.strip("\n").splitlines()
    non_empty = [l for l in raw_lines if l.strip()]
    min_lead = min((len(l) - len(l.lstrip(" "))) for l in non_empty) if non_empty else 0
    out = []
    for l in raw_lines:
        if not l.strip():
            out.append("")
        else:
            out.append(base_indent + l[min_lead:])
    return out


def replace_block(lines: list[str], old_block: str, new_block: str, label: str) -> list[str]:
    """Find old_block by whitespace-normalized lines (ignoring blank lines in match) and replace."""
    old_norm = [norm_line(l) for l in old_block.strip("\n").splitlines() if l.strip()]
    if not old_norm:
        raise ValueError(f"[{label}] Empty old_block")

    # Build index of non-empty normalized lines in file
    non_empty_indices = []
    non_empty_norms = []
    for idx, l in enumerate(lines):
        if l.strip():
            non_empty_indices.append(idx)
            non_empty_norms.append(norm_line(l))

    n = len(old_norm)
    matches = []
    for i in range(len(non_empty_norms) - n + 1):
        if non_empty_norms[i : i + n] == old_norm:
            start_line = non_empty_indices[i]
            end_line = non_empty_indices[i + n - 1] + 1
            matches.append((start_line, end_line))

    if len(matches) == 0:
        raise RuntimeError(f"[{label}] Pattern not found!\n  First line expected: {old_norm[0]}")
    if len(matches) > 1:
        raise RuntimeError(f"[{label}] Pattern matched {len(matches)} times (expected 1)")

    start_line, end_line = matches[0]
    base_indent = detect_indent(lines[start_line])
    replacement = reindent_block(new_block, base_indent)
    return lines[:start_line] + replacement + lines[end_line:]


# =============================================================================
# 1. gnucash/gnome/gnc-retirement-engine.hpp
# =============================================================================
HPP_EDITS = [
    (
        "hpp: AccountBuckets spouse_tax_deferred",
        """
        struct AccountBuckets
        {
            double taxable = 0.0;
            double taxable_basis = 0.0; // Cost basis for capital gains estimation
            double tax_deferred = 0.0; // 401(k), Traditional IRA, 403(b)
            double tax_free = 0.0; // Roth IRA, Roth 401(k)
            double hsa = 0.0; // Health Savings Account

            double total() const noexcept
            {
                return taxable + tax_deferred + tax_free + hsa;
            }
        };
        """,
        """
        struct AccountBuckets
        {
            double taxable = 0.0;
            double taxable_basis = 0.0; // Cost basis for capital gains estimation
            double tax_deferred = 0.0; // 401(k), Traditional IRA, 403(b) (primary / combined)
            double spouse_tax_deferred = 0.0; // Optional spouse-owned 401(k)/403(b)/IRA for exact RMDs
            double tax_free = 0.0; // Roth IRA, Roth 401(k)
            double hsa = 0.0; // Health Savings Account

            double total() const noexcept
            {
                return taxable + tax_deferred + spouse_tax_deferred + tax_free + hsa;
            }
        };
        """,
    ),
    (
        "hpp: PlanInput ACA household size & Rule of 55",
        """
        // ACA Marketplace (pre-Medicare, retired & age < 65)
        bool enable_aca = true;
        double aca_benchmark_premium = 8500.0; // Annual SLCSP per adult (today's $)
        bool aca_enforce_400_cliff = true;
        """,
        """
        // ACA Marketplace (pre-Medicare, retired & age < 65)
        bool enable_aca = true;
        double aca_benchmark_premium = 8500.0; // Annual SLCSP per adult (today's $)
        bool aca_enforce_400_cliff = true;
        int aca_household_size = 0; // 0 = auto (number of alive adults; set 3+ if claiming dependents)

        // Early Withdrawal Penalty (10% on pre-59.5 tax-deferred draws unless Rule of 55 applies)
        bool model_early_withdrawal_penalty = true;
        bool rule_of_55_eligible = false;        // Primary separated >= age 55 with employer 401(k)/403(b)
        bool spouse_rule_of_55_eligible = false; // Spouse separated >= age 55 with employer 401(k)/403(b)
        """,
    ),
    (
        "hpp: YearProjection early_withdrawal_penalty",
        """
        double state_tax = 0.0;
        double irmaa_surcharge = 0.0;
        double aca_premium = 0.0;
        double total_tax = 0.0;
        """,
        """
        double state_tax = 0.0;
        double irmaa_surcharge = 0.0;
        double aca_premium = 0.0;
        double early_withdrawal_penalty = 0.0;
        double total_tax = 0.0;
        """,
    ),
    (
        "hpp: compute_aca_premium household_size_override",
        """
        /** Compute net annual ACA marketplace premium after subsidies (0 if age >= 65). */
        double compute_aca_premium(double magi,
                                   FilingStatus status,
                                   int age,
                                   double benchmark_per_adult_real,
                                   bool enforce_400_cliff,
                                   double inf_factor) noexcept;
        """,
        """
        /** Compute net annual ACA marketplace premium after subsidies (0 if age >= 65). */
        double compute_aca_premium(double magi,
                                   FilingStatus status,
                                   int age,
                                   double benchmark_per_adult_real,
                                   bool enforce_400_cliff,
                                   double inf_factor,
                                   int household_size_override = 0) noexcept;
        """,
    ),
]

# =============================================================================
# 2. gnucash/gnome/gnc-retirement-engine.cpp
# =============================================================================
ENGINE_CPP_EDITS = [
    (
        "engine: 2026 Federal ordinary/LTCG brackets & standard_deduction",
        """
        // 2025/2026 Federal ordinary income brackets (base-year dollars, inflation-indexed)
        constexpr std::array<TaxBracket, 7> kSingleOrdinary {{
            { 11925.0, 0.10 },
            { 48475.0, 0.12 },
            { 103350.0, 0.22 },
            { 197300.0, 0.24 },
            { 250525.0, 0.32 },
            { 626350.0, 0.35 },
            { std::numeric_limits<double>::infinity(), 0.37 }
        }};

        constexpr std::array<TaxBracket, 7> kMfjOrdinary {{
            { 23850.0, 0.10 },
            { 96950.0, 0.12 },
            { 206700.0, 0.22 },
            { 394600.0, 0.24 },
            { 501050.0, 0.32 },
            { 751600.0, 0.35 },
            { std::numeric_limits<double>::infinity(), 0.37 }
        }};

        // 2025/2026 LTCG brackets
        constexpr std::array<TaxBracket, 3> kSingleLtcg {{
            { 48350.0, 0.00 },
            { 533400.0, 0.15 },
            { std::numeric_limits<double>::infinity(), 0.20 }
        }};

        constexpr std::array<TaxBracket, 3> kMfjLtcg {{
            { 96700.0, 0.00 },
            { 600050.0, 0.15 },
            { std::numeric_limits<double>::infinity(), 0.20 }
        }};

        double standard_deduction(FilingStatus status, int age, double inf_factor)
        {
            double base = (status == FilingStatus::MarriedFilingJointly) ? 30000.0 : 15000.0;
            if (age >= 65)
                base += (status == FilingStatus::MarriedFilingJointly) ? 3200.0 : 2000.0;
            return base * inf_factor;
        }
        """,
        """
        // 2026 Federal ordinary income brackets (Rev. Proc. 2025-32, inflation-indexed)
        constexpr std::array<TaxBracket, 7> kSingleOrdinary {{
            { 12400.0, 0.10 },
            { 50400.0, 0.12 },
            { 105700.0, 0.22 },
            { 201775.0, 0.24 },
            { 256225.0, 0.32 },
            { 640600.0, 0.35 },
            { std::numeric_limits<double>::infinity(), 0.37 }
        }};

        constexpr std::array<TaxBracket, 7> kMfjOrdinary {{
            { 24800.0, 0.10 },
            { 100800.0, 0.12 },
            { 211400.0, 0.22 },
            { 403550.0, 0.24 },
            { 512450.0, 0.32 },
            { 768700.0, 0.35 },
            { std::numeric_limits<double>::infinity(), 0.37 }
        }};

        // 2026 LTCG brackets
        constexpr std::array<TaxBracket, 3> kSingleLtcg {{
            { 49450.0, 0.00 },
            { 545500.0, 0.15 },
            { std::numeric_limits<double>::infinity(), 0.20 }
        }};

        constexpr std::array<TaxBracket, 3> kMfjLtcg {{
            { 98900.0, 0.00 },
            { 613700.0, 0.15 },
            { std::numeric_limits<double>::infinity(), 0.20 }
        }};

        double standard_deduction(FilingStatus status, int seniors_65_plus, double inf_factor)
        {
            const bool mfj = (status == FilingStatus::MarriedFilingJointly);
            double base = mfj ? 32200.0 : 16100.0;
            const int n_seniors = std::clamp(seniors_65_plus, 0, mfj ? 2 : 1);
            base += n_seniors * (mfj ? 1650.0 : 2050.0);
            return base * inf_factor;
        }
        """,
    ),
    (
        "engine: 2026 compute_irmaa with medicare_adults & tier 5",
        """
        // Approximate annual Medicare Part B + D IRMAA surcharge per person (x2 for MFJ)
        double compute_irmaa(double magi, FilingStatus status, int age, double inf_factor)
        {
            if (age < 65)
                return 0.0;
            bool mfj = (status == FilingStatus::MarriedFilingJointly);
            double mult = mfj ? 2.0 : 1.0;
            double t1 = (mfj ? 212000.0 : 106000.0) * inf_factor;
            double t2 = (mfj ? 266000.0 : 133000.0) * inf_factor;
            double t3 = (mfj ? 334000.0 : 167000.0) * inf_factor;
            double t4 = (mfj ? 400000.0 : 200000.0) * inf_factor;

            double per_person = 0.0;
            if (magi > t4) per_person = 5500.0;
            else if (magi > t3) per_person = 4000.0;
            else if (magi > t2) per_person = 2500.0;
            else if (magi > t1) per_person = 1050.0;
            return per_person * mult * inf_factor;
        }
        """,
        """
        // 2026 Medicare Part B + D annual IRMAA surcharge per Medicare-enrolled adult
        double compute_irmaa(double magi, FilingStatus status, int medicare_adults, double inf_factor)
        {
            if (medicare_adults <= 0)
                return 0.0;
            const bool mfj = (status == FilingStatus::MarriedFilingJointly);
            const double t1 = (mfj ? 218000.0 : 109000.0) * inf_factor;
            const double t2 = (mfj ? 274000.0 : 137000.0) * inf_factor;
            const double t3 = (mfj ? 342000.0 : 171000.0) * inf_factor;
            const double t4 = (mfj ? 410000.0 : 205000.0) * inf_factor;
            const double t5 = (mfj ? 750000.0 : 500000.0) * inf_factor;

            double per_person = 0.0;
            if (magi > t5)      per_person = 6936.0;
            else if (magi > t4) per_person = 6355.0;
            else if (magi > t3) per_person = 4620.0;
            else if (magi > t2) per_person = 2885.0;
            else if (magi > t1) per_person = 1148.0;
            return per_person * static_cast<double>(medicare_adults) * inf_factor;
        }
        """,
    ),
    (
        "engine: TaxBreakdown early_penalty",
        """
        struct TaxBreakdown
        {
            double ordinary = 0.0;
            double ltcg = 0.0;
            double niit = 0.0;
            double state = 0.0;
            double irmaa = 0.0;
            double aca = 0.0;
            int marginal_bracket_pct = 10;
            int irmaa_tier = 0;
            bool cliff_warning = false;
            double agi = 0.0;
            double total() const noexcept { return ordinary + ltcg + niit + state + irmaa + aca; }
        };
        """,
        """
        struct TaxBreakdown
        {
            double ordinary = 0.0;
            double ltcg = 0.0;
            double niit = 0.0;
            double state = 0.0;
            double irmaa = 0.0;
            double aca = 0.0;
            double early_penalty = 0.0;
            int marginal_bracket_pct = 10;
            int irmaa_tier = 0;
            bool cliff_warning = false;
            double agi = 0.0;
            double total() const noexcept { return ordinary + ltcg + niit + state + irmaa + aca + early_penalty; }
        };
        """,
    ),
    (
        "engine: 2026 irmaa_tier_from_magi",
        """
        int irmaa_tier_from_magi(double magi, FilingStatus status, int age, double inf_factor)
        {
            if (age < 65)
                return 0;
            bool mfj = (status == FilingStatus::MarriedFilingJointly);
            double t1 = (mfj ? 212000.0 : 106000.0) * inf_factor;
            double t2 = (mfj ? 266000.0 : 133000.0) * inf_factor;
            double t3 = (mfj ? 334000.0 : 167000.0) * inf_factor;
            double t4 = (mfj ? 400000.0 : 200000.0) * inf_factor;
            if (magi > t4) return 4;
            if (magi > t3) return 3;
            if (magi > t2) return 2;
            if (magi > t1) return 1;
            return 0;
        }
        """,
        """
        int irmaa_tier_from_magi(double magi, FilingStatus status, int medicare_adults, double inf_factor)
        {
            if (medicare_adults <= 0)
                return 0;
            const bool mfj = (status == FilingStatus::MarriedFilingJointly);
            const double t1 = (mfj ? 218000.0 : 109000.0) * inf_factor;
            const double t2 = (mfj ? 274000.0 : 137000.0) * inf_factor;
            const double t3 = (mfj ? 342000.0 : 171000.0) * inf_factor;
            const double t4 = (mfj ? 410000.0 : 205000.0) * inf_factor;
            const double t5 = (mfj ? 750000.0 : 500000.0) * inf_factor;
            if (magi > t5) return 5;
            if (magi > t4) return 4;
            if (magi > t3) return 3;
            if (magi > t2) return 2;
            if (magi > t1) return 1;
            return 0;
        }
        """,
    ),
    (
        "engine: compute_year_taxes (2026 IRMAA, medicare_adults, aca_hh_size, early_penalty)",
        """
        TaxBreakdown compute_year_taxes(const PlanInput& input,
                                        FilingStatus year_status,
                                        double ordinary_non_ss, double ss_benefit,
                                        double cap_gains, double retirement_dist,
                                        bool retired, int age, int aca_adults,
                                        double inf_factor,
                                        double irmaa_magi_override = -1.0)
        {
            double ss_taxable = taxable_ss_portion(ss_benefit, ordinary_non_ss, cap_gains, year_status);
            double agi = ordinary_non_ss + ss_taxable + cap_gains;
            double ded = standard_deduction(year_status, age, inf_factor);
            double taxable_ord = std::max(0.0, ordinary_non_ss + ss_taxable - ded);
            double leftover_ded = std::max(0.0, ded - (ordinary_non_ss + ss_taxable));
            double taxable_cg = std::max(0.0, cap_gains - leftover_ded);

            double irmaa_magi = (irmaa_magi_override >= 0.0) ? irmaa_magi_override : agi;
            TaxBreakdown tb;
            tb.agi = agi;
            tb.ordinary = compute_ordinary_tax(taxable_ord, year_status, inf_factor);
            tb.ltcg = compute_ltcg_tax(taxable_ord, taxable_cg, year_status, inf_factor);
            tb.niit = compute_niit(agi, cap_gains, year_status, inf_factor);
            tb.state = compute_state_tax(input.state, ordinary_non_ss, ss_benefit, cap_gains,
                                         retirement_dist, year_status, age, inf_factor);
            tb.irmaa = compute_irmaa(irmaa_magi, year_status, age, inf_factor);
            tb.marginal_bracket_pct = marginal_ordinary_pct(taxable_ord, year_status, inf_factor);
            tb.irmaa_tier = irmaa_tier_from_magi(irmaa_magi, year_status, age, inf_factor);

            // Check proximity (within $5,000 real) to IRMAA thresholds or 400% FPL ACA cliff
            const double warn_buf = 5000.0 * inf_factor;
            if (age >= 65)
            {
                bool mfj = (year_status == FilingStatus::MarriedFilingJointly);
                const double tiers[4] = {
                    (mfj ? 212000.0 : 106000.0) * inf_factor,
                    (mfj ? 266000.0 : 133000.0) * inf_factor,
                    (mfj ? 334000.0 : 167000.0) * inf_factor,
                    (mfj ? 400000.0 : 200000.0) * inf_factor
                };
                for (double t : tiers)
                {
                    if (irmaa_magi <= t && (t - irmaa_magi) <= warn_buf)
                        tb.cliff_warning = true;
                }
            }
            if (retired && input.enable_aca && aca_adults > 0)
            {
                FilingStatus aca_status = (aca_adults >= 2) ? FilingStatus::MarriedFilingJointly : FilingStatus::Single;
                tb.aca = compute_aca_premium(agi, aca_status, 60,
                                             input.aca_benchmark_premium,
                                             input.aca_enforce_400_cliff, inf_factor);
                if (input.aca_enforce_400_cliff)
                {
                    double fpl400 = 4.0 * (15650.0 + (aca_adults - 1) * 5500.0) * inf_factor;
                    if (agi <= fpl400 && (fpl400 - agi) <= warn_buf)
                        tb.cliff_warning = true;
                }
            }
            return tb;
        }
        """,
        """
        TaxBreakdown compute_year_taxes(const PlanInput& input,
                                        FilingStatus year_status,
                                        double ordinary_non_ss, double ss_benefit,
                                        double cap_gains, double retirement_dist,
                                        bool retired, int age, int aca_adults,
                                        int medicare_adults,
                                        double inf_factor,
                                        double irmaa_magi_override = -1.0,
                                        int aca_hh_size = 0,
                                        double early_penalty_base = 0.0)
        {
            double ss_taxable = taxable_ss_portion(ss_benefit, ordinary_non_ss, cap_gains, year_status);
            double agi = ordinary_non_ss + ss_taxable + cap_gains;
            double ded = standard_deduction(year_status, medicare_adults, inf_factor);
            double taxable_ord = std::max(0.0, ordinary_non_ss + ss_taxable - ded);
            double leftover_ded = std::max(0.0, ded - (ordinary_non_ss + ss_taxable));
            double taxable_cg = std::max(0.0, cap_gains - leftover_ded);

            double irmaa_magi = (irmaa_magi_override >= 0.0) ? irmaa_magi_override : agi;
            TaxBreakdown tb;
            tb.agi = agi;
            tb.ordinary = compute_ordinary_tax(taxable_ord, year_status, inf_factor);
            tb.ltcg = compute_ltcg_tax(taxable_ord, taxable_cg, year_status, inf_factor);
            tb.niit = compute_niit(agi, cap_gains, year_status, inf_factor);
            tb.state = compute_state_tax(input.state, ordinary_non_ss, ss_benefit, cap_gains,
                                         retirement_dist, year_status, age, inf_factor);
            tb.irmaa = compute_irmaa(irmaa_magi, year_status, medicare_adults, inf_factor);
            tb.early_penalty = (early_penalty_base > 0.0) ? (0.10 * early_penalty_base) : 0.0;
            tb.marginal_bracket_pct = marginal_ordinary_pct(taxable_ord, year_status, inf_factor);
            tb.irmaa_tier = irmaa_tier_from_magi(irmaa_magi, year_status, medicare_adults, inf_factor);

            // Check proximity (within $5,000 real) to IRMAA thresholds or 400% FPL ACA cliff
            const double warn_buf = 5000.0 * inf_factor;
            if (medicare_adults > 0)
            {
                const bool mfj = (year_status == FilingStatus::MarriedFilingJointly);
                const double tiers[5] = {
                    (mfj ? 218000.0 : 109000.0) * inf_factor,
                    (mfj ? 274000.0 : 137000.0) * inf_factor,
                    (mfj ? 342000.0 : 171000.0) * inf_factor,
                    (mfj ? 410000.0 : 205000.0) * inf_factor,
                    (mfj ? 750000.0 : 500000.0) * inf_factor
                };
                for (double t : tiers)
                {
                    if (irmaa_magi <= t && (t - irmaa_magi) <= warn_buf)
                        tb.cliff_warning = true;
                }
            }
            if (retired && input.enable_aca && aca_adults > 0)
            {
                FilingStatus aca_status = (aca_adults >= 2) ? FilingStatus::MarriedFilingJointly : FilingStatus::Single;
                const int eff_hh = (aca_hh_size > 0) ? aca_hh_size : aca_adults;
                tb.aca = compute_aca_premium(agi, aca_status, 60,
                                             input.aca_benchmark_premium,
                                             input.aca_enforce_400_cliff, inf_factor, eff_hh);
                if (input.aca_enforce_400_cliff)
                {
                    double fpl400 = 4.0 * (15650.0 + std::max(0, eff_hh - 1) * 5500.0) * inf_factor;
                    if (agi <= fpl400 && (fpl400 - agi) <= warn_buf)
                        tb.cliff_warning = true;
                }
            }
            return tb;
        }
        """,
    ),
    (
        "engine: simulate_with_returns signature & initial balances",
        """
        PlanResult simulate_with_returns(const PlanInput& input,
                                         WithdrawalStrategy strategy,
                                         int ss_claim_age,
                                         int spouse_ss_claim_age,
                                         double annual_spending_real,
                                         const std::vector<double>& annual_returns)
        {
            PlanResult res;
            res.chosen_strategy = strategy;
            res.chosen_ss_age = ss_claim_age;
            res.chosen_spouse_ss_age = spouse_ss_claim_age;

            const int n_years = plan_num_years(input);
            res.schedule.reserve(static_cast<size_t>(n_years));

            double bal_tax = std::max(0.0, input.initial_balances.taxable);
            // Prefer explicitly-set basis over auto-computed basis; fall back to taxable_basis_pct
            double bal_basis = (input.initial_balances.taxable_basis > 0.0)
                ? std::clamp(input.initial_balances.taxable_basis, 0.0, bal_tax)
                : bal_tax * std::clamp(input.taxable_basis_pct, 0.0, 1.0);
            double bal_def = std::max(0.0, input.initial_balances.tax_deferred);
            double bal_roth = std::max(0.0, input.initial_balances.tax_free);
            double bal_hsa = std::max(0.0, input.initial_balances.hsa);
        """,
        """
        PlanResult simulate_with_returns(const PlanInput& input,
                                         WithdrawalStrategy strategy,
                                         int ss_claim_age,
                                         int spouse_ss_claim_age,
                                         double annual_spending_real,
                                         const std::vector<double>& annual_returns,
                                         const std::vector<double>& annual_inflations = {})
        {
            PlanResult res;
            res.chosen_strategy = strategy;
            res.chosen_ss_age = ss_claim_age;
            res.chosen_spouse_ss_age = spouse_ss_claim_age;

            const int n_years = plan_num_years(input);
            res.schedule.reserve(static_cast<size_t>(n_years));

            double bal_tax = std::max(0.0, input.initial_balances.taxable);
            // Prefer explicitly-set basis over auto-computed basis; fall back to taxable_basis_pct
            double bal_basis = (input.initial_balances.taxable_basis > 0.0)
                ? std::clamp(input.initial_balances.taxable_basis, 0.0, bal_tax)
                : bal_tax * std::clamp(input.taxable_basis_pct, 0.0, 1.0);
            double bal_def = std::max(0.0, input.initial_balances.tax_deferred);
            double bal_def_sp = input.has_spouse ? std::max(0.0, input.initial_balances.spouse_tax_deferred) : 0.0;
            const bool split_def_owners = input.has_spouse && (input.initial_balances.spouse_tax_deferred > 0.0);
            double bal_roth = std::max(0.0, input.initial_balances.tax_free);
            double bal_hsa = std::max(0.0, input.initial_balances.hsa);
        """,
    ),
    (
        "engine: yearly loop inflation, medicare_adults, aca_hh_size",
        """
        double guardrail_mult = 1.0;
        std::vector<double> agi_history;
        agi_history.reserve(static_cast<size_t>(n_years));

        for (int i = 0; i < n_years; ++i)
        {
            const int age = input.current_age + i;
            const int sp_age = input.spouse_current_age + i;
            const bool p_alive = (age <= input.horizon_age);
            const bool s_alive = input.has_spouse && (sp_age <= input.spouse_horizon_age);
            const int year = input.start_year + i;
            const double inf = std::pow(1.0 + input.inflation, i);
            const bool retired = (!p_alive || age >= input.retirement_age);
            const double ret = (i < static_cast<int>(annual_returns.size()))
                ? annual_returns[static_cast<size_t>(i)]
                : input.nominal_return;

            const FilingStatus year_status = (p_alive && s_alive)
                ? input.filing_status
                : (input.has_spouse ? FilingStatus::Single : input.filing_status);
            const int tax_age = std::max(p_alive ? age : 0, s_alive ? sp_age : 0);
            const int aca_adults = (p_alive && age < 65 ? 1 : 0) + (s_alive && sp_age < 65 ? 1 : 0);
        """,
        """
        double guardrail_mult = 1.0;
        std::vector<double> agi_history;
        agi_history.reserve(static_cast<size_t>(n_years));
        double cum_inf = 1.0;

        for (int i = 0; i < n_years; ++i)
        {
            const int age = input.current_age + i;
            const int sp_age = input.spouse_current_age + i;
            const bool p_alive = (age <= input.horizon_age);
            const bool s_alive = input.has_spouse && (sp_age <= input.spouse_horizon_age);
            const int year = input.start_year + i;
            if (i > 0)
            {
                const double yr_inf = (static_cast<size_t>(i - 1) < annual_inflations.size())
                    ? annual_inflations[static_cast<size_t>(i - 1)]
                    : input.inflation;
                cum_inf *= (1.0 + yr_inf);
            }
            const double inf = cum_inf;
            const bool retired = (!p_alive || age >= input.retirement_age);
            const double ret = (i < static_cast<int>(annual_returns.size()))
                ? annual_returns[static_cast<size_t>(i)]
                : input.nominal_return;

            const FilingStatus year_status = (p_alive && s_alive)
                ? input.filing_status
                : (input.has_spouse ? FilingStatus::Single : input.filing_status);
            const int tax_age = std::max(p_alive ? age : 0, s_alive ? sp_age : 0);
            const int aca_adults = (p_alive && age < 65 ? 1 : 0) + (s_alive && sp_age < 65 ? 1 : 0);
            const int alive_adults = (p_alive ? 1 : 0) + (s_alive ? 1 : 0);
            const int aca_hh_size = (input.aca_household_size > 0)
                ? std::max(alive_adults, input.aca_household_size)
                : alive_adults;
            const int medicare_adults = input.has_spouse
                ? ((p_alive && age >= 65 ? 1 : 0) + (s_alive && sp_age >= 65 ? 1 : 0))
                : ((p_alive && age >= 65)
                       ? (year_status == FilingStatus::MarriedFilingJointly ? 2 : 1)
                       : 0);
        """,
    ),
    (
        "engine: spouse pre-tax contribution routing",
        """
        if (s_alive && sp_age < input.spouse_retirement_age)
        {
            double sc_def = input.spouse_contrib_tax_deferred * inf;
            double sc_roth = input.spouse_contrib_tax_free * inf;
            bal_def += sc_def;
            bal_roth += sc_roth;
            c_total += sc_def + sc_roth;
        }
        """,
        """
        if (s_alive && sp_age < input.spouse_retirement_age)
        {
            double sc_def = input.spouse_contrib_tax_deferred * inf;
            double sc_roth = input.spouse_contrib_tax_free * inf;
            if (split_def_owners)
                bal_def_sp += sc_def;
            else
                bal_def += sc_def;
            bal_roth += sc_roth;
            c_total += sc_def + sc_roth;
        }
        """,
    ),
    (
        "engine: per-spouse RMDs, realized_cg, draw_deferred, early_penalty_base",
        """
        // 3. Required Minimum Distribution (RMD)
        double rmd = 0.0;
        if (bal_def > 0.0)
        {
            if (input.has_spouse && p_alive && s_alive)
            {
                if (age >= input.rmd_start_age)
                    rmd += (0.5 * bal_def) / rmd_divisor(age);
                if (sp_age >= input.spouse_rmd_start_age)
                    rmd += (0.5 * bal_def) / rmd_divisor(sp_age);
            }
            else if (p_alive && age >= input.rmd_start_age)
            {
                rmd = bal_def / rmd_divisor(age);
            }
            else if (s_alive && sp_age >= input.spouse_rmd_start_age)
            {
                rmd = bal_def / rmd_divisor(sp_age);
            }
            rmd = std::min(bal_def, rmd);
        }
        yp.rmd_amount = rmd;

        // 4. Withdrawals & Roth Conversions
        double w_tax = 0.0;
        double w_def = rmd;
        double w_roth = 0.0;
        double w_hsa = 0.0;
        double roth_conv = 0.0;

        auto gain_ratio = [&]() -> double {
            if (bal_tax <= 1e-6) return 0.0;
            return std::clamp((bal_tax - bal_basis) / bal_tax, 0.0, 1.0);
        };

        auto draw_taxable = [&](double gross_needed) -> double {
            double take = std::min(bal_tax, std::max(0.0, gross_needed));
            if (take > 0.0 && bal_tax > 1e-9)
            {
                double frac = take / bal_tax;
                bal_basis *= (1.0 - frac);
                bal_tax -= take;
                w_tax += take;
            }
            return take;
        };

        auto draw_deferred = [&](double gross_needed) -> double {
            double avail = std::max(0.0, bal_def - w_def);
            double take = std::min(avail, std::max(0.0, gross_needed));
            w_def += take;
            return take;
        };

        auto draw_hsa = [&](double gross_needed) -> double {
            double take = std::min(bal_hsa, std::max(0.0, gross_needed));
            bal_hsa -= take;
            w_hsa += take;
            return take;
        };

        auto draw_roth = [&](double gross_needed) -> double {
            double take = std::min(bal_roth, std::max(0.0, gross_needed));
            bal_roth -= take;
            w_roth += take;
            return take;
        };

        // Apply RMD from tax-deferred first
        bal_def -= w_def;
        """,
        """
        // 3. Required Minimum Distribution (RMD)
        double rmd = 0.0;
        double rmd_p = 0.0;
        double rmd_s = 0.0;
        if (split_def_owners)
        {
            if (p_alive && bal_def > 0.0 && age >= input.rmd_start_age)
                rmd_p = std::min(bal_def, bal_def / rmd_divisor(age));
            if (s_alive && bal_def_sp > 0.0 && sp_age >= input.spouse_rmd_start_age)
                rmd_s = std::min(bal_def_sp, bal_def_sp / rmd_divisor(sp_age));
            // Surviving spouse inherits deceased spouse's pre-tax IRA
            if (!p_alive && s_alive && bal_def > 0.0)
            {
                bal_def_sp += bal_def;
                bal_def = 0.0;
                if (sp_age >= input.spouse_rmd_start_age)
                    rmd_s = std::min(bal_def_sp, bal_def_sp / rmd_divisor(sp_age));
            }
            else if (!s_alive && p_alive && bal_def_sp > 0.0)
            {
                bal_def += bal_def_sp;
                bal_def_sp = 0.0;
                if (age >= input.rmd_start_age)
                    rmd_p = std::min(bal_def, bal_def / rmd_divisor(age));
            }
            rmd = rmd_p + rmd_s;
        }
        else if (bal_def > 0.0)
        {
            if (input.has_spouse && p_alive && s_alive)
            {
                if (age >= input.rmd_start_age)
                    rmd += (0.5 * bal_def) / rmd_divisor(age);
                if (sp_age >= input.spouse_rmd_start_age)
                    rmd += (0.5 * bal_def) / rmd_divisor(sp_age);
            }
            else if (p_alive && age >= input.rmd_start_age)
            {
                rmd = bal_def / rmd_divisor(age);
            }
            else if (s_alive && sp_age >= input.spouse_rmd_start_age)
            {
                rmd = bal_def / rmd_divisor(sp_age);
            }
            rmd = std::min(bal_def, rmd);
            rmd_p = rmd;
        }
        yp.rmd_amount = rmd;

        // 4. Withdrawals & Roth Conversions
        double w_tax = 0.0;
        double w_def_p = rmd_p;
        double w_def_s = rmd_s;
        double w_def = rmd;
        double w_roth = 0.0;
        double w_hsa = 0.0;
        double roth_conv = 0.0;
        double realized_cg = 0.0;

        auto draw_taxable = [&](double gross_needed) -> double {
            double take = std::min(bal_tax, std::max(0.0, gross_needed));
            if (take > 0.0 && bal_tax > 1e-9)
            {
                double frac = take / bal_tax;
                double basis_used = bal_basis * frac;
                realized_cg += std::max(0.0, take - basis_used);
                bal_basis -= basis_used;
                bal_tax -= take;
                w_tax += take;
            }
            return take;
        };

        const bool p_early_exempt = (age >= 60) || (input.rule_of_55_eligible && age >= 55);
        const bool s_early_exempt = (sp_age >= 60) || (input.spouse_rule_of_55_eligible && sp_age >= 55);
        auto draw_deferred = [&](double gross_needed) -> double {
            double rem = std::max(0.0, gross_needed);
            double took = 0.0;
            auto take_p = [&]() {
                double t = std::min(bal_def, rem);
                bal_def -= t; w_def_p += t; w_def += t; rem -= t; took += t;
            };
            auto take_s = [&]() {
                double t = std::min(bal_def_sp, rem);
                bal_def_sp -= t; w_def_s += t; w_def += t; rem -= t; took += t;
            };
            if (split_def_owners && !p_early_exempt && s_early_exempt)
            {
                take_s();
                if (rem > 0.0) take_p();
            }
            else
            {
                take_p();
                if (split_def_owners && rem > 0.0) take_s();
            }
            return took;
        };
        auto early_penalty_base = [&]() -> double {
            if (!input.model_early_withdrawal_penalty) return 0.0;
            double pen = 0.0;
            if (w_def_p > 0.0 && !p_early_exempt) pen += w_def_p;
            if (w_def_s > 0.0 && !s_early_exempt) pen += w_def_s;
            return pen;
        };

        auto draw_hsa = [&](double gross_needed) -> double {
            double take = std::min(bal_hsa, std::max(0.0, gross_needed));
            bal_hsa -= take;
            w_hsa += take;
            return take;
        };

        auto draw_roth = [&](double gross_needed) -> double {
            double take = std::min(bal_roth, std::max(0.0, gross_needed));
            bal_roth -= take;
            w_roth += take;
            return take;
        };

        // Apply RMD from tax-deferred first
        bal_def -= rmd_p;
        bal_def_sp -= rmd_s;
        """,
    ),
    (
        "engine: iterative gross-up, Roth conversion, final tax, shortfall, non-compounding basis",
        """
        if (retired)
        {
            const double target_net = target_net_spend;

            // Fixed-point / iterative gross-up (converges in 4-6 iterations)
            for (int iter = 0; iter < 6; ++iter)
            {
                double ord_inc = pension + tips + bridge + w_def + roth_conv;
                double cg = w_tax * gain_ratio();
                TaxBreakdown tb = compute_year_taxes(input, year_status, ord_inc, ss, cg, ord_inc, true, tax_age, aca_adults, inf, irmaa_lookback);
                double event_outflow = std::max(0.0, -yp.lump_sum_net);
                double current_net = ss + pension + tips + bridge + w_tax + w_def + w_hsa + w_roth - event_outflow - tb.total();
                double gap = target_net - current_net;
                if (gap <= 1.0)
                    break;

                // Draw in strategy order (inflate gap slightly for marginal tax)
                double rem = gap * 1.12;
                if (strategy == WithdrawalStrategy::TaxDeferredFirst)
                {
                    // Take from tax-deferred (excluding already-taken w_def)
                    double take_d = std::min(bal_def, rem);
                    bal_def -= take_d;
                    w_def += take_d;
                    rem -= take_d;

                    if (rem > 0.0) rem -= draw_taxable(rem);
                    if (rem > 0.0) rem -= draw_hsa(rem);
                    if (rem > 0.0) rem -= draw_roth(rem);
                }
                else
                {
                    // StandardTaxableFirst or RothBracketFill*
                    rem -= draw_taxable(rem);
                    if (rem > 0.0)
                    {
                        double take_d = std::min(bal_def, rem);
                        bal_def -= take_d;
                        w_def += take_d;
                        rem -= take_d;
                    }
                    if (rem > 0.0) rem -= draw_hsa(rem);
                    if (rem > 0.0) rem -= draw_roth(rem);
                }
            }
            (void)draw_deferred; // helper kept for clarity

            // Roth conversion to fill target bracket (if strategy requests it and funds exist)
            double conv_rate = roth_conversion_target_rate(strategy);
            if (conv_rate > 0.0 && bal_def > 0.0)
            {
                double ded = standard_deduction(year_status, tax_age, inf);
                double ceiling = bracket_ceiling_taxable(year_status, conv_rate, inf);
                double ss_tax = taxable_ss_portion(ss, pension + w_def, w_tax * gain_ratio(),
                                                   year_status);
                double current_taxable_ord = std::max(0.0, pension + w_def + ss_tax - ded);
                double headroom = std::max(0.0, ceiling - current_taxable_ord);
                double conv = std::min(bal_def, headroom);

                // Pay conversion tax from taxable if available, otherwise cap conversion
                if (conv > 0.0)
                {
                    TaxBreakdown tb_before = compute_year_taxes(
                        input, year_status, pension + w_def, ss, w_tax * gain_ratio(), pension + w_def, true, tax_age, aca_adults, inf);
                    TaxBreakdown tb_after = compute_year_taxes(
                        input, year_status, pension + w_def + conv, ss, w_tax * gain_ratio(), pension + w_def + conv, true, tax_age, aca_adults, inf);
                    double extra_tax = std::max(0.0, tb_after.total() - tb_before.total());
                    if (extra_tax <= bal_tax)
                    {
                        draw_taxable(extra_tax);
                        bal_def -= conv;
                        bal_roth += conv;
                        roth_conv = conv;
                    }
                    else if (bal_tax > 0.0)
                    {
                        // Scale conversion so taxable can cover the tax
                        double scale = bal_tax / extra_tax;
                        double scaled_conv = conv * scale * 0.95;
                        bal_def -= scaled_conv;
                        bal_roth += scaled_conv;
                        roth_conv = scaled_conv;
                        draw_taxable(bal_tax);
                    }
                }
            }
        }

        // Compute final taxes for the year
        double cap_gains = w_tax * gain_ratio();
        double ord_inc = pension + tips + bridge + w_def + roth_conv;
        TaxBreakdown tb = compute_year_taxes(input, year_status, ord_inc, ss, cap_gains, ord_inc, retired, tax_age, aca_adults, inf, irmaa_lookback);
        agi_history.push_back(tb.agi);

        // Exclude one-time lump-sum expense outflows from regular spending / RMD surplus
        double event_outflow = std::max(0.0, -yp.lump_sum_net);
        double gross_inflow = ss + pension + tips + bridge + w_tax + w_def + w_hsa + w_roth - event_outflow;
        double net_spend = retired ? std::max(0.0, gross_inflow - tb.total()) : 0.0;
        if (retired && input.reinvest_rmd_surplus && net_spend > target_net_spend)
        {
            double surplus = net_spend - target_net_spend;
            bal_tax += surplus;
            bal_basis += surplus;
            yp.rmd_reinvested = surplus;
            net_spend = target_net_spend;
        }
        double net_spend_real = net_spend / inf;

        if (retired && net_spend_real + 1.0 < annual_spending_real * spend_mult)
        {
            yp.shortfall = true;
            any_shortfall = true;
        }
        if (retired && spend_mult > 0.0)
            min_spending_real = std::min(min_spending_real, net_spend_real / spend_mult);

        // 5. Apply market return to remaining end-of-year balances (per-bucket rates)
        bal_tax *= (1.0 + effective_ret(input.return_taxable, ret));
        bal_def *= (1.0 + effective_ret(input.return_tax_deferred, ret));
        bal_roth *= (1.0 + effective_ret(input.return_tax_free, ret));
        bal_hsa *= (1.0 + effective_ret(input.return_hsa, ret));
        // Grow basis at the same rate as the taxable bucket (maintains gain ratio)
        if (bal_tax > 1e-9)
            bal_basis *= (1.0 + effective_ret(input.return_taxable, ret));

        double total_nom = bal_tax + bal_def + bal_roth + bal_hsa;
        double total_real = total_nom / inf;
        cum_taxes_real += tb.total() / inf;

        yp.end_taxable = bal_tax;
        yp.end_tax_deferred = bal_def;
        yp.end_tax_free = bal_roth;
        yp.end_hsa = bal_hsa;
        yp.end_total_nominal = total_nom;
        yp.end_total_real = total_real;

        yp.roth_conversion = roth_conv;
        yp.withdraw_taxable = w_tax;
        yp.withdraw_tax_deferred = w_def;
        yp.withdraw_tax_free = w_roth;
        yp.withdraw_hsa = w_hsa;

        yp.ordinary_tax = tb.ordinary;
        yp.ltcg_tax = tb.ltcg;
        yp.niit_tax = tb.niit;
        yp.state_tax = tb.state;
        yp.irmaa_surcharge = tb.irmaa;
        yp.aca_premium = tb.aca;
        yp.total_tax = tb.total();
        """,
        """
        if (retired)
        {
            const double target_net = target_net_spend;

            // Fixed-point / iterative gross-up (converges in 4-6 iterations)
            for (int iter = 0; iter < 6; ++iter)
            {
                double ord_inc = pension + tips + bridge + w_def + roth_conv;
                double ret_dist = pension + w_def + roth_conv;
                TaxBreakdown tb = compute_year_taxes(
                    input, year_status, ord_inc, ss, realized_cg, ret_dist,
                    true, tax_age, aca_adults, medicare_adults, inf,
                    irmaa_lookback, aca_hh_size, early_penalty_base());
                double event_outflow = std::max(0.0, -yp.lump_sum_net);
                double current_net = ss + pension + tips + bridge + w_tax + w_def + w_hsa + w_roth - event_outflow - tb.total();
                double gap = target_net - current_net;
                if (gap <= 1.0)
                    break;

                // Draw in strategy order (inflate gap slightly for marginal tax)
                double rem = gap * 1.12;
                if (strategy == WithdrawalStrategy::TaxDeferredFirst)
                {
                    rem -= draw_deferred(rem);
                    if (rem > 0.0) rem -= draw_taxable(rem);
                    if (rem > 0.0) rem -= draw_hsa(rem);
                    if (rem > 0.0) rem -= draw_roth(rem);
                }
                else
                {
                    // StandardTaxableFirst or RothBracketFill*
                    rem -= draw_taxable(rem);
                    if (rem > 0.0) rem -= draw_deferred(rem);
                    if (rem > 0.0) rem -= draw_hsa(rem);
                    if (rem > 0.0) rem -= draw_roth(rem);
                }
            }

            // Roth conversion to fill target bracket (if strategy requests it and funds exist)
            double conv_rate = roth_conversion_target_rate(strategy);
            double total_def_avail = bal_def + bal_def_sp;
            if (conv_rate > 0.0 && total_def_avail > 0.0)
            {
                const double base_ord = pension + tips + bridge + w_def;
                const double base_ret_dist = pension + w_def;
                double ded = standard_deduction(year_status, medicare_adults, inf);
                double ceiling = bracket_ceiling_taxable(year_status, conv_rate, inf);
                double ss_tax = taxable_ss_portion(ss, base_ord, realized_cg, year_status);
                double current_taxable_ord = std::max(0.0, base_ord + ss_tax - ded);
                double headroom = std::max(0.0, ceiling - current_taxable_ord);
                double conv = std::min(total_def_avail, headroom);

                // Pay conversion tax from taxable if available, otherwise cap conversion
                if (conv > 0.0)
                {
                    TaxBreakdown tb_before = compute_year_taxes(
                        input, year_status, base_ord, ss, realized_cg, base_ret_dist,
                        true, tax_age, aca_adults, medicare_adults, inf,
                        irmaa_lookback, aca_hh_size, early_penalty_base());
                    TaxBreakdown tb_after = compute_year_taxes(
                        input, year_status, base_ord + conv, ss, realized_cg, base_ret_dist + conv,
                        true, tax_age, aca_adults, medicare_adults, inf,
                        irmaa_lookback, aca_hh_size, early_penalty_base());
                    double extra_tax = std::max(0.0, tb_after.total() - tb_before.total());
                    auto apply_conv = [&](double amount) {
                        double from_p = std::min(bal_def, amount);
                        bal_def -= from_p;
                        double from_s = std::min(bal_def_sp, amount - from_p);
                        bal_def_sp -= from_s;
                        bal_roth += (from_p + from_s);
                        roth_conv = from_p + from_s;
                    };
                    if (extra_tax <= bal_tax)
                    {
                        draw_taxable(extra_tax);
                        apply_conv(conv);
                    }
                    else if (bal_tax > 0.0)
                    {
                        // Scale conversion so taxable can cover the tax
                        double scale = bal_tax / extra_tax;
                        double scaled_conv = conv * scale * 0.95;
                        apply_conv(scaled_conv);
                        draw_taxable(bal_tax);
                    }
                }
            }
        }

        // Compute final taxes for the year
        double ord_inc = pension + tips + bridge + w_def + roth_conv;
        double ret_dist = pension + w_def + roth_conv;
        TaxBreakdown tb = compute_year_taxes(
            input, year_status, ord_inc, ss, realized_cg, ret_dist,
            retired, tax_age, aca_adults, medicare_adults, inf,
            irmaa_lookback, aca_hh_size, early_penalty_base());
        agi_history.push_back(tb.agi);

        // Exclude one-time lump-sum expense outflows from regular spending / RMD surplus
        double event_outflow = std::max(0.0, -yp.lump_sum_net);
        double gross_inflow = ss + pension + tips + bridge + w_tax + w_def + w_hsa + w_roth - event_outflow;
        double net_spend = retired ? std::max(0.0, gross_inflow - tb.total()) : 0.0;
        if (retired && input.reinvest_rmd_surplus && net_spend > target_net_spend)
        {
            double surplus = net_spend - target_net_spend;
            bal_tax += surplus;
            bal_basis += surplus;
            yp.rmd_reinvested = surplus;
            net_spend = target_net_spend;
        }
        double net_spend_real = net_spend / inf;

        if (retired && net_spend + 1.0 < target_net_spend)
        {
            yp.shortfall = true;
            any_shortfall = true;
        }
        if (retired && spend_mult > 0.0)
        {
            double core_spend_real = std::max(0.0, (net_spend - debt_nom - ltc_nom) / inf);
            min_spending_real = std::min(min_spending_real, core_spend_real / spend_mult);
        }

        // 5. Apply market return to remaining end-of-year balances (per-bucket rates)
        // Note: bal_basis is intentionally NOT compounded with market appreciation.
        bal_tax *= (1.0 + effective_ret(input.return_taxable, ret));
        bal_def *= (1.0 + effective_ret(input.return_tax_deferred, ret));
        bal_def_sp *= (1.0 + effective_ret(input.return_tax_deferred, ret));
        bal_roth *= (1.0 + effective_ret(input.return_tax_free, ret));
        bal_hsa *= (1.0 + effective_ret(input.return_hsa, ret));

        double total_nom = bal_tax + bal_def + bal_def_sp + bal_roth + bal_hsa;
        double total_real = total_nom / inf;
        cum_taxes_real += tb.total() / inf;

        yp.end_taxable = bal_tax;
        yp.end_tax_deferred = bal_def + bal_def_sp;
        yp.end_tax_free = bal_roth;
        yp.end_hsa = bal_hsa;
        yp.end_total_nominal = total_nom;
        yp.end_total_real = total_real;

        yp.roth_conversion = roth_conv;
        yp.withdraw_taxable = w_tax;
        yp.withdraw_tax_deferred = w_def;
        yp.withdraw_tax_free = w_roth;
        yp.withdraw_hsa = w_hsa;

        yp.ordinary_tax = tb.ordinary;
        yp.ltcg_tax = tb.ltcg;
        yp.niit_tax = tb.niit;
        yp.state_tax = tb.state;
        yp.irmaa_surcharge = tb.irmaa;
        yp.aca_premium = tb.aca;
        yp.early_withdrawal_penalty = tb.early_penalty;
        yp.total_tax = tb.total();
        """,
    ),
    (
        "engine: final bequest uses cum_inf and bal_def_sp",
        """
        const double last_inf = std::pow(1.0 + input.inflation, std::max(0, n_years - 1));
        // After-tax bequest using configurable heir marginal tax rate on tax-deferred balances
        const double heir_keep = 1.0 - std::clamp(input.heir_tax_rate, 0.0, 0.60);
        double after_tax_bequest_nom = bal_tax + bal_roth + bal_hsa * 0.85 + bal_def * heir_keep;
        """,
        """
        const double last_inf = cum_inf;
        // After-tax bequest using configurable heir marginal tax rate on tax-deferred balances
        const double heir_keep = 1.0 - std::clamp(input.heir_tax_rate, 0.0, 0.60);
        double after_tax_bequest_nom = bal_tax + bal_roth + bal_hsa * 0.85 + (bal_def + bal_def_sp) * heir_keep;
        """,
    ),
    (
        "engine: run_sequence_stress_tests respects glide path",
        """
        std::vector<StressScenarioResult> out;
        // 1. Baseline expected return
        std::vector<double> r_base(static_cast<size_t>(n_years), input.nominal_return);
        out.push_back(eval("Baseline (Expected Return)", input, r_base));

        // 2. Early Retirement Crash (-25% Yr 1, -10% Yr 2)
        std::vector<double> r_crash = r_base;
        if (ret_idx < n_years) r_crash[static_cast<size_t>(ret_idx)] = -0.25;
        if (ret_idx + 1 < n_years) r_crash[static_cast<size_t>(ret_idx + 1)] = -0.10;
        out.push_back(eval("Early Crash (-25% / -10% at Retirement)", input, r_crash));

        // 3. Lost Decade (0% nominal return for 5 yrs at retirement)
        std::vector<double> r_flat = r_base;
        for (int k = 0; k < 5 && ret_idx + k < n_years; ++k)
            r_flat[static_cast<size_t>(ret_idx + k)] = 0.0;
        out.push_back(eval("Lost Decade (0% for 5 yrs at Retirement)", input, r_flat));

        // 4. Stagflation (+2% inflation, -1.5% return)
        PlanInput stag = input;
        stag.inflation = std::min(0.15, input.inflation + 0.02);
        stag.nominal_return = std::max(0.0, input.nominal_return - 0.015);
        std::vector<double> r_stag(static_cast<size_t>(n_years), stag.nominal_return);
        out.push_back(eval("Stagflation (+2% Inflation, -1.5% Return)", stag, r_stag));
        """,
        """
        std::vector<StressScenarioResult> out;
        // 1. Baseline expected return
        std::vector<double> r_base(static_cast<size_t>(n_years), input.nominal_return);
        if (input.enable_glide_path)
        {
            for (int i = 0; i < n_years; ++i)
                r_base[static_cast<size_t>(i)] = glide_path_return_vol(input, input.current_age + i).first;
        }
        out.push_back(eval("Baseline (Expected Return)", input, r_base));

        // 2. Early Retirement Crash (-25% Yr 1, -10% Yr 2)
        std::vector<double> r_crash = r_base;
        if (ret_idx < n_years) r_crash[static_cast<size_t>(ret_idx)] = -0.25;
        if (ret_idx + 1 < n_years) r_crash[static_cast<size_t>(ret_idx + 1)] = -0.10;
        out.push_back(eval("Early Crash (-25% / -10% at Retirement)", input, r_crash));

        // 3. Lost Decade (0% nominal return for 5 yrs at retirement)
        std::vector<double> r_flat = r_base;
        for (int k = 0; k < 5 && ret_idx + k < n_years; ++k)
            r_flat[static_cast<size_t>(ret_idx + k)] = 0.0;
        out.push_back(eval("Lost Decade (0% for 5 yrs at Retirement)", input, r_flat));

        // 4. Stagflation (+2% inflation, -1.5% return)
        PlanInput stag = input;
        stag.inflation = std::min(0.15, input.inflation + 0.02);
        stag.nominal_return = std::max(0.0, input.nominal_return - 0.015);
        std::vector<double> r_stag = r_base;
        for (double& r : r_stag)
            r = std::max(0.0, r - 0.015);
        out.push_back(eval("Stagflation (+2% Inflation, -1.5% Return)", stag, r_stag));
        """,
    ),
    (
        "engine: historical CPI-U & pre-retirement backward indexing",
        """
        // Historical US S&P 500 & 10-Yr Treasury total returns (1928-2024, 97 years)
        struct HistYear { int yr; double eq; double bd; };
        static constexpr HistYear kHist[] = {
            {1928, 0.438, 0.008}, {1929, -0.083, 0.042}, {1930, -0.251, 0.045}, {1931, -0.438, -0.026},
            {1932, -0.086, 0.088}, {1933, 0.500, 0.019}, {1934, -0.012, 0.080}, {1935, 0.467, 0.045},
            {1936, 0.319, 0.050}, {1937, -0.353, 0.014}, {1938, 0.293, 0.042}, {1939, -0.011, 0.044},
            {1940, -0.107, 0.054}, {1941, -0.128, -0.020}, {1942, 0.192, 0.023}, {1943, 0.251, 0.025},
            {1944, 0.190, 0.026}, {1945, 0.358, 0.038}, {1946, -0.084, 0.031}, {1947, 0.052, 0.009},
            {1948, 0.057, 0.020}, {1949, 0.183, 0.047}, {1950, 0.308, 0.004}, {1951, 0.237, -0.003},
            {1952, 0.182, 0.023}, {1953, -0.012, 0.041}, {1954, 0.526, 0.033}, {1955, 0.326, -0.013},
            {1956, 0.074, -0.023}, {1957, -0.105, 0.068}, {1958, 0.437, -0.021}, {1959, 0.121, -0.026},
            {1960, 0.003, 0.116}, {1961, 0.266, 0.021}, {1962, -0.088, 0.057}, {1963, 0.226, 0.017},
            {1964, 0.164, 0.037}, {1965, 0.124, 0.007}, {1966, -0.100, 0.029}, {1967, 0.238, -0.016},
            {1968, 0.108, 0.033}, {1969, -0.082, -0.050}, {1970, 0.036, 0.168}, {1971, 0.142, 0.098},
            {1972, 0.188, 0.028}, {1973, -0.143, 0.037}, {1974, -0.259, 0.020}, {1975, 0.370, 0.036},
            {1976, 0.238, 0.160}, {1977, -0.070, 0.013}, {1978, 0.065, -0.008}, {1979, 0.185, 0.007},
            {1980, 0.317, -0.030}, {1981, -0.047, 0.082}, {1982, 0.204, 0.328}, {1983, 0.223, 0.032},
            {1984, 0.061, 0.137}, {1985, 0.312, 0.257}, {1986, 0.185, 0.243}, {1987, 0.058, -0.050},
            {1988, 0.165, 0.082}, {1989, 0.315, 0.177}, {1990, -0.031, 0.062}, {1991, 0.302, 0.150},
            {1992, 0.075, 0.094}, {1993, 0.100, 0.142}, {1994, 0.013, -0.080}, {1995, 0.372, 0.235},
            {1996, 0.227, 0.014}, {1997, 0.331, 0.099}, {1998, 0.283, 0.149}, {1999, 0.209, -0.083},
            {2000, -0.090, 0.167}, {2001, -0.119, 0.056}, {2002, -0.220, 0.151}, {2003, 0.284, 0.004},
            {2004, 0.107, 0.045}, {2005, 0.048, 0.029}, {2006, 0.156, 0.020}, {2007, 0.055, 0.102},
            {2008, -0.366, 0.201}, {2009, 0.259, -0.111}, {2010, 0.148, 0.085}, {2011, 0.021, 0.160},
            {2012, 0.159, 0.030}, {2013, 0.321, -0.091}, {2014, 0.135, 0.107}, {2015, 0.014, 0.013},
            {2016, 0.118, 0.007}, {2017, 0.216, 0.028}, {2018, -0.042, -0.000}, {2019, 0.312, 0.096},
            {2020, 0.180, 0.113}, {2021, 0.285, -0.044}, {2022, -0.180, -0.178}, {2023, 0.261, 0.039},
            {2024, 0.249, 0.015}
        };
        static constexpr int kHistCount = static_cast<int>(sizeof(kHist) / sizeof(kHist[0]));
        const int sp_ss = (spouse_ss_claim_age >= 62 && spouse_ss_claim_age <= 70)
            ? spouse_ss_claim_age : input.spouse_ss_claim_age;
        const int n_years = plan_num_years(input);
        const int ret_idx = std::clamp(input.retirement_age - input.current_age, 0, std::max(0, n_years - 1));

        auto run_from_start = [&](const char* label, int start_idx) -> HistoricalBacktestResult {
            std::vector<double> rets(static_cast<size_t>(n_years));
            for (int i = 0; i < n_years; ++i)
            {
                double eq_wt = input.enable_glide_path
                    ? std::clamp(((input.current_age + i < input.retirement_age)
                                  ? input.equity_pct_pre_ret : input.equity_pct_in_ret) / 100.0, 0.0, 1.0)
                    : 0.60;
                // Align retirement year to start_idx for crisis stress, or chronological from start_idx
                int hidx = (start_idx + std::max(0, i - ret_idx)) % kHistCount;
                if (i < ret_idx)
                    hidx = (start_idx + i) % kHistCount;
                rets[static_cast<size_t>(i)] = eq_wt * kHist[hidx].eq + (1.0 - eq_wt) * kHist[hidx].bd;
            }
            PlanResult r = simulate_with_returns(input, strategy, ss_claim_age, sp_ss, annual_spending_real, rets);
        """,
        """
        // Historical US S&P 500, 10-Yr Treasury total returns, and CPI-U inflation (1928-2024, 97 years)
        struct HistYear { int yr; double eq; double bd; double cpi; };
        static constexpr HistYear kHist[] = {
            {1928,  0.438,  0.008, -0.012}, {1929, -0.083,  0.042,  0.006}, {1930, -0.251,  0.045, -0.064}, {1931, -0.438, -0.026, -0.093},
            {1932, -0.086,  0.088, -0.103}, {1933,  0.500,  0.019,  0.008}, {1934, -0.012,  0.080,  0.015}, {1935,  0.467,  0.045,  0.030},
            {1936,  0.319,  0.050,  0.014}, {1937, -0.353,  0.014,  0.029}, {1938,  0.293,  0.042, -0.028}, {1939, -0.011,  0.044,  0.000},
            {1940, -0.107,  0.054,  0.007}, {1941, -0.128, -0.020,  0.099}, {1942,  0.192,  0.023,  0.090}, {1943,  0.251,  0.025,  0.030},
            {1944,  0.190,  0.026,  0.023}, {1945,  0.358,  0.038,  0.022}, {1946, -0.084,  0.031,  0.181}, {1947,  0.052,  0.009,  0.088},
            {1948,  0.057,  0.020,  0.030}, {1949,  0.183,  0.047, -0.021}, {1950,  0.308,  0.004,  0.059}, {1951,  0.237, -0.003,  0.060},
            {1952,  0.182,  0.023,  0.008}, {1953, -0.012,  0.041,  0.007}, {1954,  0.526,  0.033, -0.007}, {1955,  0.326, -0.013,  0.004},
            {1956,  0.074, -0.023,  0.030}, {1957, -0.105,  0.068,  0.029}, {1958,  0.437, -0.021,  0.018}, {1959,  0.121, -0.026,  0.017},
            {1960,  0.003,  0.116,  0.014}, {1961,  0.266,  0.021,  0.007}, {1962, -0.088,  0.057,  0.013}, {1963,  0.226,  0.017,  0.016},
            {1964,  0.164,  0.037,  0.010}, {1965,  0.124,  0.007,  0.019}, {1966, -0.100,  0.029,  0.035}, {1967,  0.238, -0.016,  0.030},
            {1968,  0.108,  0.033,  0.047}, {1969, -0.082, -0.050,  0.062}, {1970,  0.036,  0.168,  0.056}, {1971,  0.142,  0.098,  0.033},
            {1972,  0.188,  0.028,  0.034}, {1973, -0.143,  0.037,  0.087}, {1974, -0.259,  0.020,  0.123}, {1975,  0.370,  0.036,  0.069},
            {1976,  0.238,  0.160,  0.049}, {1977, -0.070,  0.013,  0.067}, {1978,  0.065, -0.008,  0.090}, {1979,  0.185,  0.007,  0.133},
            {1980,  0.317, -0.030,  0.125}, {1981, -0.047,  0.082,  0.089}, {1982,  0.204,  0.328,  0.038}, {1983,  0.223,  0.032,  0.038},
            {1984,  0.061,  0.137,  0.039}, {1985,  0.312,  0.257,  0.038}, {1986,  0.185,  0.243,  0.011}, {1987,  0.058, -0.050,  0.044},
            {1988,  0.165,  0.082,  0.044}, {1989,  0.315,  0.177,  0.046}, {1990, -0.031,  0.062,  0.061}, {1991,  0.302,  0.150,  0.031},
            {1992,  0.075,  0.094,  0.029}, {1993,  0.100,  0.142,  0.027}, {1994,  0.013, -0.080,  0.027}, {1995,  0.372,  0.235,  0.025},
            {1996,  0.227,  0.014,  0.033}, {1997,  0.331,  0.099,  0.017}, {1998,  0.283,  0.149,  0.016}, {1999,  0.209, -0.083,  0.027},
            {2000, -0.090,  0.167,  0.034}, {2001, -0.119,  0.056,  0.016}, {2002, -0.220,  0.151,  0.024}, {2003,  0.284,  0.004,  0.019},
            {2004,  0.107,  0.045,  0.033}, {2005,  0.048,  0.029,  0.034}, {2006,  0.156,  0.020,  0.025}, {2007,  0.055,  0.102,  0.041},
            {2008, -0.366,  0.201,  0.001}, {2009,  0.259, -0.111,  0.027}, {2010,  0.148,  0.085,  0.015}, {2011,  0.021,  0.160,  0.030},
            {2012,  0.159,  0.030,  0.017}, {2013,  0.321, -0.091,  0.015}, {2014,  0.135,  0.107,  0.008}, {2015,  0.014,  0.013,  0.007},
            {2016,  0.118,  0.007,  0.021}, {2017,  0.216,  0.028,  0.021}, {2018, -0.042, -0.000,  0.019}, {2019,  0.312,  0.096,  0.023},
            {2020,  0.180,  0.113,  0.014}, {2021,  0.285, -0.044,  0.070}, {2022, -0.180, -0.178,  0.065}, {2023,  0.261,  0.039,  0.034},
            {2024,  0.249,  0.015,  0.029}
        };
        static constexpr int kHistCount = static_cast<int>(sizeof(kHist) / sizeof(kHist[0]));
        const int sp_ss = (spouse_ss_claim_age >= 62 && spouse_ss_claim_age <= 70)
            ? spouse_ss_claim_age : input.spouse_ss_claim_age;
        const int n_years = plan_num_years(input);
        const int ret_idx = std::clamp(input.retirement_age - input.current_age, 0, std::max(0, n_years - 1));

        auto run_from_start = [&](const char* label, int start_idx) -> HistoricalBacktestResult {
            std::vector<double> rets(static_cast<size_t>(n_years));
            std::vector<double> infs(static_cast<size_t>(n_years));
            for (int i = 0; i < n_years; ++i)
            {
                double eq_wt = input.enable_glide_path
                    ? std::clamp(((input.current_age + i < input.retirement_age)
                                  ? input.equity_pct_pre_ret : input.equity_pct_in_ret) / 100.0, 0.0, 1.0)
                    : 0.60;
                // Align retirement year to start_idx; count backward cleanly for pre-retirement years
                int offset = i - ret_idx;
                int hidx = ((start_idx + offset) % kHistCount + kHistCount) % kHistCount;
                rets[static_cast<size_t>(i)] = eq_wt * kHist[hidx].eq + (1.0 - eq_wt) * kHist[hidx].bd;
                infs[static_cast<size_t>(i)] = kHist[hidx].cpi;
            }
            PlanResult r = simulate_with_returns(input, strategy, ss_claim_age, sp_ss, annual_spending_real, rets, infs);
        """,
    ),
    (
        "engine: compute_aca_premium household_size_override",
        """
        double compute_aca_premium(double magi,
                                   FilingStatus status,
                                   int age,
                                   double benchmark_per_adult_real,
                                   bool enforce_400_cliff,
                                   double inf_factor) noexcept
        {
            if (age >= 65 || benchmark_per_adult_real <= 0.0)
                return 0.0;

            const int adults = (status == FilingStatus::MarriedFilingJointly) ? 2 : 1;
            const double benchmark = benchmark_per_adult_real * adults * inf_factor;
            const double fpl = (15650.0 + (adults - 1) * 5500.0) * inf_factor;
            const double fpl_pct = (fpl > 0.0) ? (magi / fpl) : 10.0;
        """,
        """
        double compute_aca_premium(double magi,
                                   FilingStatus status,
                                   int age,
                                   double benchmark_per_adult_real,
                                   bool enforce_400_cliff,
                                   double inf_factor,
                                   int household_size_override) noexcept
        {
            if (age >= 65 || benchmark_per_adult_real <= 0.0)
                return 0.0;

            const int adults = (status == FilingStatus::MarriedFilingJointly) ? 2 : 1;
            const int hh_size = (household_size_override > 0) ? household_size_override : adults;
            const double benchmark = benchmark_per_adult_real * adults * inf_factor;
            const double fpl = (15650.0 + std::max(0, hh_size - 1) * 5500.0) * inf_factor;
            const double fpl_pct = (fpl > 0.0) ? (magi / fpl) : 10.0;
        """,
    ),
    (
        "engine: serialize_plan_ini new fields",
        """
        oss << "enable_aca=" << (input.enable_aca ? "true" : "false") << "\\n";
        oss << "aca_benchmark_premium=" << input.aca_benchmark_premium << "\\n";
        oss << "aca_enforce_400_cliff=" << (input.aca_enforce_400_cliff ? "true" : "false") << "\\n";
        """,
        """
        oss << "enable_aca=" << (input.enable_aca ? "true" : "false") << "\\n";
        oss << "aca_benchmark_premium=" << input.aca_benchmark_premium << "\\n";
        oss << "aca_enforce_400_cliff=" << (input.aca_enforce_400_cliff ? "true" : "false") << "\\n";
        oss << "aca_household_size=" << input.aca_household_size << "\\n";
        oss << "model_early_withdrawal_penalty=" << (input.model_early_withdrawal_penalty ? "true" : "false") << "\\n";
        oss << "rule_of_55_eligible=" << (input.rule_of_55_eligible ? "true" : "false") << "\\n";
        oss << "spouse_rule_of_55_eligible=" << (input.spouse_rule_of_55_eligible ? "true" : "false") << "\\n";
        """,
    ),
    (
        "engine: deserialize_plan_ini new fields",
        """
        else if (lkey == "enable_aca") { in.enable_aca = parse_bool(val, in.enable_aca); saw_plan_key = true; }
        else if (lkey == "aca_benchmark_premium") { in.aca_benchmark_premium = std::max(0.0, std::stod(val)); saw_plan_key = true; }
        else if (lkey == "aca_enforce_400_cliff") { in.aca_enforce_400_cliff = parse_bool(val, in.aca_enforce_400_cliff); saw_plan_key = true; }
        """,
        """
        else if (lkey == "enable_aca") { in.enable_aca = parse_bool(val, in.enable_aca); saw_plan_key = true; }
        else if (lkey == "aca_benchmark_premium") { in.aca_benchmark_premium = std::max(0.0, std::stod(val)); saw_plan_key = true; }
        else if (lkey == "aca_enforce_400_cliff") { in.aca_enforce_400_cliff = parse_bool(val, in.aca_enforce_400_cliff); saw_plan_key = true; }
        else if (lkey == "aca_household_size") { in.aca_household_size = std::clamp(std::stoi(val), 0, 12); saw_plan_key = true; }
        else if (lkey == "model_early_withdrawal_penalty") { in.model_early_withdrawal_penalty = parse_bool(val, in.model_early_withdrawal_penalty); saw_plan_key = true; }
        else if (lkey == "rule_of_55_eligible") { in.rule_of_55_eligible = parse_bool(val, in.rule_of_55_eligible); saw_plan_key = true; }
        else if (lkey == "spouse_rule_of_55_eligible") { in.spouse_rule_of_55_eligible = parse_bool(val, in.spouse_rule_of_55_eligible); saw_plan_key = true; }
        """,
    ),
    (
        "engine: parse_json_string_at full UTF-8 decoding",
        """
        case 'u':
            if (i + 4 < json.size())
            {
                try
                {
                    unsigned int cp = static_cast<unsigned int>(std::stoul(json.substr(i + 1, 4), nullptr, 16));
                    if (cp < 0x80)
                        out.push_back(static_cast<char>(cp));
                    i += 4;
                }
                catch (...) { out.push_back('u'); }
            }
        """,
        """
        case 'u':
            if (i + 4 < json.size())
            {
                try
                {
                    unsigned int cp = static_cast<unsigned int>(std::stoul(json.substr(i + 1, 4), nullptr, 16));
                    if (cp >= 0xD800 && cp <= 0xDBFF && i + 10 < json.size() &&
                        json[i + 5] == '\\\\' && json[i + 6] == 'u')
                    {
                        unsigned int lo = static_cast<unsigned int>(std::stoul(json.substr(i + 7, 4), nullptr, 16));
                        if (lo >= 0xDC00 && lo <= 0xDFFF)
                        {
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                            i += 6;
                        }
                    }
                    if (cp < 0x80)
                    {
                        out.push_back(static_cast<char>(cp));
                    }
                    else if (cp < 0x800)
                    {
                        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                    else if (cp < 0x10000)
                    {
                        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                    else if (cp <= 0x10FFFF)
                    {
                        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                    i += 4;
                }
                catch (...) { out.push_back('u'); }
            }
        """,
    ),
    (
        "engine: extract_ai_response_text skip Gemini thought parts",
        """
        if (provider == AiProvider::Gemini)
        {
            size_t cand = response_json.find("\\"candidates\\"");
            size_t pos = (cand != std::string::npos) ? cand : 0;
            std::string combined;
            while ((pos = response_json.find("\\"text\\"", pos)) != std::string::npos)
            {
                size_t colon = response_json.find(':', pos + 6);
                if (colon == std::string::npos) break;
                size_t val = colon + 1;
                while (val < response_json.size() && std::isspace(static_cast<unsigned char>(response_json[val]))) ++val;
                if (val < response_json.size() && response_json[val] == '"')
                    combined += parse_json_string_at(response_json, val);
                pos += 6;
            }
            return combined.empty() ? response_json : combined;
        }
        """,
        """
        if (provider == AiProvider::Gemini)
        {
            size_t cand = response_json.find("\\"candidates\\"");
            size_t pos = (cand != std::string::npos) ? cand : 0;
            std::string combined;
            while ((pos = response_json.find("\\"text\\"", pos)) != std::string::npos)
            {
                // Skip Gemini 2.5+ chain-of-thought parts marked with "thought": true
                size_t obj_start = response_json.rfind('{', pos);
                size_t obj_end = response_json.find('}', pos);
                if (obj_start != std::string::npos && obj_end != std::string::npos)
                {
                    std::string part_obj = response_json.substr(obj_start, obj_end - obj_start + 1);
                    size_t th = part_obj.find("\\"thought\\"");
                    if (th != std::string::npos)
                    {
                        size_t tc = part_obj.find(':', th + 9);
                        if (tc != std::string::npos)
                        {
                            size_t tv = tc + 1;
                            while (tv < part_obj.size() && std::isspace(static_cast<unsigned char>(part_obj[tv]))) ++tv;
                            if (part_obj.compare(tv, 4, "true") == 0)
                            {
                                pos += 6;
                                continue;
                            }
                        }
                    }
                }
                size_t colon = response_json.find(':', pos + 6);
                if (colon == std::string::npos) break;
                size_t val = colon + 1;
                while (val < response_json.size() && std::isspace(static_cast<unsigned char>(response_json[val]))) ++val;
                if (val < response_json.size() && response_json[val] == '"')
                    combined += parse_json_string_at(response_json, val);
                pos += 6;
            }
            return combined.empty() ? response_json : combined;
        }
        """,
    ),
]

# =============================================================================
# 3. gnucash/gnome/gnc-plugin-page-retirement.cpp
# =============================================================================
UI_CPP_EDITS = [
    (
        "ui: MappedAccount spouse_owned",
        """
        struct MappedAccount
        {
            std::string full_name;
            double balance = 0.0;
            TaxBucket bucket = TaxBucket::Taxable;
            bool included = true;
        };
        """,
        """
        struct MappedAccount
        {
            std::string full_name;
            double balance = 0.0;
            TaxBucket bucket = TaxBucket::Taxable;
            bool included = true;
            bool spouse_owned = false;
        };
        """,
    ),
    (
        "ui: ACCT_COL_OWNER_STR",
        """
        enum
        {
            ACCT_COL_INCLUDE = 0,
            ACCT_COL_NAME,
            ACCT_COL_BAL,
            ACCT_COL_BUCKET_STR,
            ACCT_COL_BUCKET_ID,
            ACCT_COL_ORIG_IDX,
            NUM_ACCT_COLS
        };
        """,
        """
        enum
        {
            ACCT_COL_INCLUDE = 0,
            ACCT_COL_NAME,
            ACCT_COL_BAL,
            ACCT_COL_BUCKET_STR,
            ACCT_COL_BUCKET_ID,
            ACCT_COL_ORIG_IDX,
            ACCT_COL_OWNER_STR,
            NUM_ACCT_COLS
        };
        """,
    ),
    (
        "ui: portable Windows MinGW64 currency formatting",
        """
        std::string fmt_currency(double v)
        {
            char buf[64];
            double av = std::abs(v);
            const char* sign = (v < -0.5) ? "-" : "";
            if (av >= 1e6)
                std::snprintf(buf, sizeof(buf), "%s$%.2fM", sign, av / 1e6);
            else
                std::snprintf(buf, sizeof(buf), "%s$%'.0f", sign, std::round(av));
            return std::string(buf);
        }

        std::string fmt_table_dollar(double v)
        {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "$%'.0f", std::round(v));
            return std::string(buf);
        }
        """,
        """
        std::string fmt_grouped_int(double v)
        {
            long long iv = std::llround(v);
            unsigned long long uv = (iv < 0) ? static_cast<unsigned long long>(-(iv + 1)) + 1ULL
                                             : static_cast<unsigned long long>(iv);
            std::string raw = std::to_string(uv);
            std::string out;
            out.reserve(raw.size() + raw.size() / 3 + 2);
            int cnt = 0;
            for (auto it = raw.rbegin(); it != raw.rend(); ++it)
            {
                if (cnt > 0 && cnt % 3 == 0)
                    out.push_back(',');
                out.push_back(*it);
                ++cnt;
            }
            std::reverse(out.begin(), out.end());
            return (iv < 0 ? "-$" : "$") + out;
        }

        std::string fmt_currency(double v)
        {
            char buf[64];
            double av = std::abs(v);
            const char* sign = (v < -0.5) ? "-" : "";
            if (av >= 1e6)
            {
                std::snprintf(buf, sizeof(buf), "%s$%.2fM", sign, av / 1e6);
                return std::string(buf);
            }
            return fmt_grouped_int(v);
        }

        std::string fmt_table_dollar(double v)
        {
            return fmt_grouped_int(v);
        }
        """,
    ),
    (
        "ui: GncPluginPageRetirementPrivate owner_page",
        """
        struct GncPluginPageRetirementPrivate
        {
            GtkWidget* root_widget = nullptr;
            GtkWidget* left_panel = nullptr;
        """,
        """
        struct GncPluginPageRetirementPrivate
        {
            GncPluginPageRetirement* owner_page = nullptr;
            GtkWidget* root_widget = nullptr;
            GtkWidget* left_panel = nullptr;
        """,
    ),
    (
        "ui: GncPluginPageRetirementPrivate ACA/Rule55 controls",
        """
        GtkCheckButton* chk_enable_aca = nullptr;
        GtkSpinButton* spin_aca_bench = nullptr;
        GtkCheckButton* chk_aca_cliff = nullptr;
        """,
        """
        GtkCheckButton* chk_enable_aca = nullptr;
        GtkSpinButton* spin_aca_bench = nullptr;
        GtkCheckButton* chk_aca_cliff = nullptr;
        GtkSpinButton* spin_aca_hh_size = nullptr;
        GtkCheckButton* chk_early_penalty = nullptr;
        GtkCheckButton* chk_rule_of_55 = nullptr;
        GtkCheckButton* chk_sp_rule_of_55 = nullptr;
        """,
    ),
    (
        "ui: GncPluginPageRetirementPrivate btn_run, plan_cancel, ai_models_cancel",
        """
        GtkWidget* btn_ai_apply = nullptr;
        GtkWidget* btn_ai_stop = nullptr;
        SoupSession* soup_session = nullptr;
        GCancellable* ai_cancel = nullptr;
        """,
        """
        GtkWidget* btn_ai_apply = nullptr;
        GtkWidget* btn_ai_stop = nullptr;
        GtkWidget* btn_run = nullptr;
        GCancellable* plan_cancel = nullptr;
        SoupSession* soup_session = nullptr;
        GCancellable* ai_cancel = nullptr;
        GCancellable* ai_models_cancel = nullptr;
        """,
    ),
    (
        "ui: init owner_page",
        """
        static void
        gnc_plugin_page_retirement_init(GncPluginPageRetirement* page)
        {
            auto priv = GNC_PLUGIN_PAGE_RETIREMENT_GET_PRIVATE(page);
            new (&priv->accounts) std::vector<MappedAccount>();
        """,
        """
        static void
        gnc_plugin_page_retirement_init(GncPluginPageRetirement* page)
        {
            auto priv = GNC_PLUGIN_PAGE_RETIREMENT_GET_PRIVATE(page);
            priv->owner_page = page;
            new (&priv->accounts) std::vector<MappedAccount>();
        """,
    ),
    (
        "ui: compute_buckets_from_accounts spouse_tax_deferred",
        """
        case TaxBucket::TaxDeferred:
            b.tax_deferred += a.balance;
            break;
        """,
        """
        case TaxBucket::TaxDeferred:
            if (a.spouse_owned)
                b.spouse_tax_deferred += a.balance;
            else
                b.tax_deferred += a.balance;
            break;
        """,
    ),
    (
        "ui: update_bucket_summary_label combined 401k/IRA",
        """
        std::string txt = "<b>Balances:</b> "
            + std::string("Taxable ") + fmt_currency(b.taxable)
            + " • 401k/IRA " + fmt_currency(b.tax_deferred)
            + " • Roth " + fmt_currency(b.tax_free)
        """,
        """
        std::string txt = "<b>Balances:</b> "
            + std::string("Taxable ") + fmt_currency(b.taxable)
            + " • 401k/IRA " + fmt_currency(b.tax_deferred + b.spouse_tax_deferred)
            + " • Roth " + fmt_currency(b.tax_free)
        """,
    ),
    (
        "ui: sync_acct_store_from_accounts owner column",
        """
        gtk_list_store_set(priv->acct_store, &iter,
                           ACCT_COL_INCLUDE, ma.included ? TRUE : FALSE,
                           ACCT_COL_NAME, ma.full_name.c_str(),
                           ACCT_COL_BAL, bal_str.c_str(),
                           ACCT_COL_BUCKET_STR, bucket_label(ma.bucket),
                           ACCT_COL_BUCKET_ID, static_cast<int>(ma.bucket),
                           ACCT_COL_ORIG_IDX, static_cast<int>(i),
                           -1);
        """,
        """
        gtk_list_store_set(priv->acct_store, &iter,
                           ACCT_COL_INCLUDE, ma.included ? TRUE : FALSE,
                           ACCT_COL_NAME, ma.full_name.c_str(),
                           ACCT_COL_BAL, bal_str.c_str(),
                           ACCT_COL_BUCKET_STR, bucket_label(ma.bucket),
                           ACCT_COL_BUCKET_ID, static_cast<int>(ma.bucket),
                           ACCT_COL_ORIG_IDX, static_cast<int>(i),
                           ACCT_COL_OWNER_STR, ma.spouse_owned ? "Spouse" : "Primary",
                           -1);
        """,
    ),
    (
        "ui: read_plan_input_from_ui new fields",
        """
        in.enable_aca = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(priv->chk_enable_aca));
        in.aca_benchmark_premium = gtk_spin_button_get_value(priv->spin_aca_bench);
        in.aca_enforce_400_cliff = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(priv->chk_aca_cliff));
        """,
        """
        in.enable_aca = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(priv->chk_enable_aca));
        in.aca_benchmark_premium = gtk_spin_button_get_value(priv->spin_aca_bench);
        in.aca_enforce_400_cliff = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(priv->chk_aca_cliff));
        if (priv->spin_aca_hh_size)
            in.aca_household_size = gtk_spin_button_get_value_as_int(priv->spin_aca_hh_size);
        if (priv->chk_early_penalty)
            in.model_early_withdrawal_penalty = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(priv->chk_early_penalty));
        if (priv->chk_rule_of_55)
            in.rule_of_55_eligible = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(priv->chk_rule_of_55));
        if (priv->chk_sp_rule_of_55)
            in.spouse_rule_of_55_eligible = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(priv->chk_sp_rule_of_55));
        """,
    ),
    (
        "ui: sync_event_store hidden index",
        """
        static void
        sync_event_store(GncPluginPageRetirementPrivate* priv)
        {
            if (!priv->event_store)
                return;
            gtk_list_store_clear(priv->event_store);
            for (const auto& ev : priv->events)
            {
                GtkTreeIter it;
                gtk_list_store_append(priv->event_store, &it);
                std::string amt_str = (ev.amount_real >= 0 ? "+" : "-") + fmt_table_dollar(std::abs(ev.amount_real));
                gtk_list_store_set(priv->event_store, &it,
                                   0, ev.age,
                                   1, ev.name.c_str(),
                                   2, amt_str.c_str(),
                                   3, bucket_label(ev.bucket),
                                   -1);
            }
        }
        """,
        """
        static void
        sync_event_store(GncPluginPageRetirementPrivate* priv)
        {
            if (!priv->event_store)
                return;
            gtk_list_store_clear(priv->event_store);
            for (size_t i = 0; i < priv->events.size(); ++i)
            {
                const auto& ev = priv->events[i];
                GtkTreeIter it;
                gtk_list_store_append(priv->event_store, &it);
                std::string amt_str = (ev.amount_real >= 0 ? "+" : "-") + fmt_table_dollar(std::abs(ev.amount_real));
                gtk_list_store_set(priv->event_store, &it,
                                   0, ev.age,
                                   1, ev.name.c_str(),
                                   2, amt_str.c_str(),
                                   3, bucket_label(ev.bucket),
                                   4, static_cast<gint>(i),
                                   -1);
            }
        }
        """,
    ),
    (
        "ui: apply_plan_input_to_ui new fields",
        """
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_enable_aca), in.enable_aca);
        gtk_spin_button_set_value(priv->spin_aca_bench, in.aca_benchmark_premium);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_aca_cliff), in.aca_enforce_400_cliff);
        """,
        """
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_enable_aca), in.enable_aca);
        gtk_spin_button_set_value(priv->spin_aca_bench, in.aca_benchmark_premium);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_aca_cliff), in.aca_enforce_400_cliff);
        if (priv->spin_aca_hh_size)
            gtk_spin_button_set_value(priv->spin_aca_hh_size, in.aca_household_size);
        if (priv->chk_early_penalty)
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_early_penalty), in.model_early_withdrawal_penalty);
        if (priv->chk_rule_of_55)
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_rule_of_55), in.rule_of_55_eligible);
        if (priv->chk_sp_rule_of_55)
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_sp_rule_of_55), in.spouse_rule_of_55_eligible);
        """,
    ),
    (
        "ui: write_ai_settings_to_keyfile restrict API key to 0600 file",
        """
        static void
        write_ai_settings_to_keyfile(GncPluginPageRetirementPrivate* priv, GKeyFile* kf, const char* group)
        {
            if (!priv || !kf || !group)
                return;
        """,
        """
        static void
        write_ai_settings_to_keyfile(GncPluginPageRetirementPrivate* priv, GKeyFile* kf, const char* group, bool include_api_key)
        {
            if (!priv || !kf || !group)
                return;
        """,
    ),
    (
        "ui: write_ai_settings_to_keyfile scrub api_key from book state",
        """
        if (priv->entry_ai_model)
            set_str("ai_model", "ai_model", gtk_entry_get_text(priv->entry_ai_model));
        if (priv->entry_ai_key)
            set_str("ai_api_key", "ai_api_key", gtk_entry_get_text(priv->entry_ai_key));
        """,
        """
        if (priv->entry_ai_model)
            set_str("ai_model", "ai_model", gtk_entry_get_text(priv->entry_ai_model));
        if (priv->entry_ai_key)
        {
            if (include_api_key)
                set_str("ai_api_key", "ai_api_key", gtk_entry_get_text(priv->entry_ai_key));
            else
            {
                g_key_file_remove_key(kf, group, "ai_api_key", nullptr);
                for (int i = 0; i <= 2; ++i)
                    g_key_file_remove_key(kf, group, ("ai_api_key_" + std::to_string(i)).c_str(), nullptr);
            }
        }
        """,
    ),
    (
        "ui: save_ai_settings include_api_key flags",
        """
        GKeyFile* kf = g_key_file_new();
        g_key_file_load_from_file(kf, cfg_path.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
        write_ai_settings_to_keyfile(priv, kf, STATE_GROUP_AI);
        if (gchar* dir = g_path_get_dirname(cfg_path.c_str()))
        {
            g_mkdir_with_parents(dir, 0700);
            g_free(dir);
        }
        g_key_file_save_to_file(kf, cfg_path.c_str(), nullptr);
        g_chmod(cfg_path.c_str(), 0600);
        g_key_file_free(kf);
        }

        if (GKeyFile* state = gnc_state_get_current())
        {
            write_ai_settings_to_keyfile(priv, state, STATE_GROUP_PLAN);
        """,
        """
        GKeyFile* kf = g_key_file_new();
        g_key_file_load_from_file(kf, cfg_path.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
        write_ai_settings_to_keyfile(priv, kf, STATE_GROUP_AI, true);
        if (gchar* dir = g_path_get_dirname(cfg_path.c_str()))
        {
            g_mkdir_with_parents(dir, 0700);
            g_free(dir);
        }
        g_key_file_save_to_file(kf, cfg_path.c_str(), nullptr);
        g_chmod(cfg_path.c_str(), 0600);
        g_key_file_free(kf);
        }

        if (GKeyFile* state = gnc_state_get_current())
        {
            write_ai_settings_to_keyfile(priv, state, STATE_GROUP_PLAN, false);
        """,
    ),
    (
        "ui: save_state_to_book new fields",
        """
        g_key_file_set_boolean(state, STATE_GROUP_PLAN, "enable_aca", in.enable_aca);
        g_key_file_set_double(state, STATE_GROUP_PLAN, "aca_benchmark_premium", in.aca_benchmark_premium);
        g_key_file_set_boolean(state, STATE_GROUP_PLAN, "aca_enforce_400_cliff", in.aca_enforce_400_cliff);
        """,
        """
        g_key_file_set_boolean(state, STATE_GROUP_PLAN, "enable_aca", in.enable_aca);
        g_key_file_set_double(state, STATE_GROUP_PLAN, "aca_benchmark_premium", in.aca_benchmark_premium);
        g_key_file_set_boolean(state, STATE_GROUP_PLAN, "aca_enforce_400_cliff", in.aca_enforce_400_cliff);
        g_key_file_set_integer(state, STATE_GROUP_PLAN, "aca_household_size", in.aca_household_size);
        g_key_file_set_boolean(state, STATE_GROUP_PLAN, "model_early_withdrawal_penalty", in.model_early_withdrawal_penalty);
        g_key_file_set_boolean(state, STATE_GROUP_PLAN, "rule_of_55_eligible", in.rule_of_55_eligible);
        g_key_file_set_boolean(state, STATE_GROUP_PLAN, "spouse_rule_of_55_eligible", in.spouse_rule_of_55_eligible);
        """,
    ),
    (
        "ui: save_state_to_book write_ai_settings_to_keyfile call",
        """
        else
            g_key_file_remove_key(state, STATE_GROUP_PLAN, "last_owlplan_path", nullptr);

        write_ai_settings_to_keyfile(priv, state, STATE_GROUP_PLAN);
        save_ai_settings(priv, false);
        """,
        """
        else
            g_key_file_remove_key(state, STATE_GROUP_PLAN, "last_owlplan_path", nullptr);

        write_ai_settings_to_keyfile(priv, state, STATE_GROUP_PLAN, false);
        save_ai_settings(priv, false);
        """,
    ),
    (
        "ui: load_state_from_book new fields",
        """
        in.enable_aca = get_bool("enable_aca", in.enable_aca);
        in.aca_benchmark_premium = std::max(0.0, get_dbl("aca_benchmark_premium", in.aca_benchmark_premium));
        in.aca_enforce_400_cliff = get_bool("aca_enforce_400_cliff", in.aca_enforce_400_cliff);
        """,
        """
        in.enable_aca = get_bool("enable_aca", in.enable_aca);
        in.aca_benchmark_premium = std::max(0.0, get_dbl("aca_benchmark_premium", in.aca_benchmark_premium));
        in.aca_enforce_400_cliff = get_bool("aca_enforce_400_cliff", in.aca_enforce_400_cliff);
        in.aca_household_size = std::clamp(get_int("aca_household_size", in.aca_household_size), 0, 12);
        in.model_early_withdrawal_penalty = get_bool("model_early_withdrawal_penalty", in.model_early_withdrawal_penalty);
        in.rule_of_55_eligible = get_bool("rule_of_55_eligible", in.rule_of_55_eligible);
        in.spouse_rule_of_55_eligible = get_bool("spouse_rule_of_55_eligible", in.spouse_rule_of_55_eligible);
        """,
    ),
    (
        "ui: load_state_from_book preserve .owlplan overrides",
        """
        apply_plan_input_to_ui(priv, in);

        // Automatically load the last saved/opened .owlplan file if it still exists
        if (gchar* last_path = g_key_file_get_string(state, STATE_GROUP_PLAN, "last_owlplan_path", nullptr))
        {
            if (last_path[0] != '\\0' && g_file_test(last_path, G_FILE_TEST_IS_REGULAR))
            {
                gchar* contents = nullptr;
                gsize length = 0;
                if (g_file_get_contents(last_path, &contents, &length, nullptr))
                {
                    PlanInput file_in = in;
                    std::vector<std::pair<std::string, TaxBucket>> file_ov;
                    std::vector<std::string> file_ex;
                    if (deserialize_plan_ini(std::string(contents, length), file_in, file_ov, &file_ex))
                    {
                        priv->last_plan_path = last_path;
                        apply_plan_input_to_ui(priv, file_in);
                        apply_account_overrides_to_ui(priv, file_ov, file_ex);
                    }
                    g_free(contents);
                }
            }
            g_free(last_path);
        }

        int chart_mode = std::clamp(get_int("chart_mode", 0), 0, 4);
        gtk_combo_box_set_active(GTK_COMBO_BOX(priv->combo_chart_mode), chart_mode);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_real_dollars),
                                     get_bool("real_dollars", true));
        bool show_params = get_bool("show_params", true);
        gtk_toggle_button_set_active(priv->btn_toggle_params, show_params);
        if (priv->left_panel)
            gtk_widget_set_visible(priv->left_panel, show_params);

        if (g_key_file_has_group(state, STATE_GROUP_ACCTS))
        """,
        """
        apply_plan_input_to_ui(priv, in);

        // Automatically load the last saved/opened .owlplan file if it still exists
        bool loaded_owlplan = false;
        if (gchar* last_path = g_key_file_get_string(state, STATE_GROUP_PLAN, "last_owlplan_path", nullptr))
        {
            if (last_path[0] != '\\0' && g_file_test(last_path, G_FILE_TEST_IS_REGULAR))
            {
                gchar* contents = nullptr;
                gsize length = 0;
                if (g_file_get_contents(last_path, &contents, &length, nullptr))
                {
                    PlanInput file_in = in;
                    std::vector<std::pair<std::string, TaxBucket>> file_ov;
                    std::vector<std::string> file_ex;
                    if (deserialize_plan_ini(std::string(contents, length), file_in, file_ov, &file_ex))
                    {
                        priv->last_plan_path = last_path;
                        loaded_owlplan = true;
                        apply_plan_input_to_ui(priv, file_in);
                        apply_account_overrides_to_ui(priv, file_ov, file_ex);
                    }
                    g_free(contents);
                }
            }
            g_free(last_path);
        }

        int chart_mode = std::clamp(get_int("chart_mode", 0), 0, 4);
        gtk_combo_box_set_active(GTK_COMBO_BOX(priv->combo_chart_mode), chart_mode);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_real_dollars),
                                     get_bool("real_dollars", true));
        bool show_params = get_bool("show_params", true);
        gtk_toggle_button_set_active(priv->btn_toggle_params, show_params);
        if (priv->left_panel)
            gtk_widget_set_visible(priv->left_panel, show_params);

        if (!loaded_owlplan && g_key_file_has_group(state, STATE_GROUP_ACCTS))
        """,
    ),
    (
        "ui: load_state_from_book preserve .owlplan exclusions",
        """
        if (g_key_file_has_group(state, STATE_GROUP_EXCLUDED))
        """,
        """
        if (!loaded_owlplan && g_key_file_has_group(state, STATE_GROUP_EXCLUDED))
        """,
    ),
    (
        "ui: run_planner background GTask header",
        """
        static void
        run_planner(GncPluginPageRetirementPrivate* priv)
        {
            PlanInput in = read_plan_input_from_ui(priv);

            priv->last_input = in;
            priv->last_result = optimize_plan(in);
            const PlanResult& res = priv->last_result;
        """,
        """
        struct PlannerTaskPayload
        {
            PlanInput input;
            PlanResult result;
            std::vector<StressScenarioResult> stress;
            SensitivityMatrix sensitivity;
            HistoricalSummary historical;
            std::vector<SsBreakEvenRow> ss_breakeven;
            GWeakRef page_ref{};

            explicit PlannerTaskPayload(GncPluginPageRetirement* page, PlanInput in)
                : input(std::move(in))
            {
                g_weak_ref_init(&page_ref, page);
            }
            ~PlannerTaskPayload()
            {
                g_weak_ref_clear(&page_ref);
            }
        };

        static void
        planner_task_worker(GTask* task, gpointer /*source*/, gpointer task_data, GCancellable* cancellable)
        {
            auto* p = static_cast<PlannerTaskPayload*>(task_data);
            if (g_cancellable_is_cancelled(cancellable))
            {
                g_task_return_boolean(task, FALSE);
                return;
            }
            p->result = optimize_plan(p->input);
            if (g_cancellable_is_cancelled(cancellable))
            {
                g_task_return_boolean(task, FALSE);
                return;
            }
            p->stress = run_sequence_stress_tests(
                p->input, p->result.chosen_strategy, p->result.chosen_ss_age,
                p->result.sustainable_spending_real, p->result.chosen_spouse_ss_age);
            p->sensitivity = run_sensitivity_matrix(
                p->input, p->result.chosen_strategy, p->result.chosen_ss_age,
                p->result.sustainable_spending_real, p->result.chosen_spouse_ss_age);
            p->historical = run_historical_backtests(
                p->input, p->result.chosen_strategy, p->result.chosen_ss_age,
                p->result.sustainable_spending_real, p->result.chosen_spouse_ss_age);
            p->ss_breakeven = compute_ss_breakeven(p->input);
            g_task_return_boolean(task, TRUE);
        }

        static void
        apply_planner_results_to_ui(GncPluginPageRetirementPrivate* priv, PlannerTaskPayload& payload)
        {
            const PlanInput& in = payload.input;
            priv->last_input = in;
            priv->last_result = std::move(payload.result);
            const PlanResult& res = priv->last_result;

            if (priv->btn_run)
                gtk_widget_set_sensitive(priv->btn_run, TRUE);
        """,
    ),
    (
        "ui: apply_planner_results_to_ui use payload.stress",
        """
        // Populate Stress Scenarios & 5x5 Sensitivity Matrix
        if (priv->stress_store && priv->sens_store)
        {
            const auto stress = run_sequence_stress_tests(
                in, res.chosen_strategy, res.chosen_ss_age,
                res.sustainable_spending_real, res.chosen_spouse_ss_age);
        """,
        """
        // Populate Stress Scenarios & 5x5 Sensitivity Matrix
        if (priv->stress_store && priv->sens_store)
        {
            const auto& stress = payload.stress;
        """,
    ),
    (
        "ui: apply_planner_results_to_ui use payload.sensitivity",
        """
        const auto mat = run_sensitivity_matrix(
            in, res.chosen_strategy, res.chosen_ss_age,
            res.sustainable_spending_real, res.chosen_spouse_ss_age);
        """,
        """
        const auto& mat = payload.sensitivity;
        """,
    ),
    (
        "ui: apply_planner_results_to_ui use payload.historical",
        """
        if (priv->hist_store)
        {
            auto hist = run_historical_backtests(
                in, res.chosen_strategy, res.chosen_ss_age,
                res.sustainable_spending_real, res.chosen_spouse_ss_age);
        """,
        """
        if (priv->hist_store)
        {
            const auto& hist = payload.historical;
        """,
    ),
    (
        "ui: apply_planner_results_to_ui use payload.ss_breakeven",
        """
        if (priv->ss_be_store)
        {
            auto be_rows = compute_ss_breakeven(in);
        """,
        """
        if (priv->ss_be_store)
        {
            const auto& be_rows = payload.ss_breakeven;
        """,
    ),
    (
        "ui: GTask completion callback & async run_planner",
        """
        if (priv->chart_area)
            gtk_widget_queue_draw(GTK_WIDGET(priv->chart_area));

        save_state_to_book(priv);
        }

        static gboolean
        on_chart_draw(GtkWidget* widget, cairo_t* cr, gpointer user_data)
        """,
        """
        if (priv->chart_area)
            gtk_widget_queue_draw(GTK_WIDGET(priv->chart_area));

        save_state_to_book(priv);
        }

        static void
        on_planner_task_done(GObject* /*source*/, GAsyncResult* res, gpointer /*user_data*/)
        {
            GTask* task = G_TASK(res);
            auto* payload = static_cast<PlannerTaskPayload*>(g_task_get_task_data(task));
            if (!payload)
                return;
            GObject* page_obj = static_cast<GObject*>(g_weak_ref_get(&payload->page_ref));
            if (!page_obj)
                return;
            struct ObjUnref { GObject* o; ~ObjUnref() { if (o) g_object_unref(o); } } guard{page_obj};
            auto* priv = GNC_PLUGIN_PAGE_RETIREMENT_GET_PRIVATE(GNC_PLUGIN_PAGE_RETIREMENT(page_obj));
            if (!priv || !priv->root_widget)
                return;
            if (g_task_propagate_boolean(task, nullptr))
                apply_planner_results_to_ui(priv, *payload);
            else if (priv->btn_run)
                gtk_widget_set_sensitive(priv->btn_run, TRUE);
        }

        static void
        run_planner(GncPluginPageRetirementPrivate* priv)
        {
            if (!priv || !priv->owner_page)
                return;
            if (priv->plan_cancel)
            {
                g_cancellable_cancel(priv->plan_cancel);
                g_object_unref(priv->plan_cancel);
            }
            priv->plan_cancel = g_cancellable_new();
            if (priv->btn_run)
                gtk_widget_set_sensitive(priv->btn_run, FALSE);
            if (priv->lbl_kpi_rec_val)
                gtk_label_set_text(priv->lbl_kpi_rec_val, _("Optimizing retirement plan..."));

            auto* payload = new PlannerTaskPayload(priv->owner_page, read_plan_input_from_ui(priv));
            GTask* task = g_task_new(nullptr, priv->plan_cancel, on_planner_task_done, nullptr);
            g_task_set_task_data(task, payload, [](gpointer p) { delete static_cast<PlannerTaskPayload*>(p); });
            g_task_run_in_thread(task, planner_task_worker);
            g_object_unref(task);
        }

        static gboolean
        on_chart_draw(GtkWidget* widget, cairo_t* cr, gpointer user_data)
        """,
    ),
    (
        "ui: AiCallCtx GWeakRef & on_ai_models_finished",
        """
        struct AiCallCtx
        {
            GncPluginPageRetirementPrivate* priv = nullptr;
            AiProvider provider = AiProvider::Ollama;
        };

        static void
        on_ai_models_finished(GObject* source, GAsyncResult* res, gpointer user_data)
        {
            std::unique_ptr<AiCallCtx> ctx(static_cast<AiCallCtx*>(user_data));
            GncPluginPageRetirementPrivate* priv = ctx->priv;
            GError* err = nullptr;
            GBytes* bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), res, &err);

            if (!priv || !priv->root_widget)
            {
                if (bytes) g_bytes_unref(bytes);
                if (err) g_error_free(err);
                return;
            }
        """,
        """
        struct AiCallCtx
        {
            GWeakRef page_ref{};
            AiProvider provider = AiProvider::Ollama;

            AiCallCtx(GncPluginPageRetirement* page, AiProvider p) : provider(p)
            {
                g_weak_ref_init(&page_ref, page);
            }
            ~AiCallCtx()
            {
                g_weak_ref_clear(&page_ref);
            }
            AiCallCtx(const AiCallCtx&) = delete;
            AiCallCtx& operator=(const AiCallCtx&) = delete;
        };

        static void
        on_ai_models_finished(GObject* source, GAsyncResult* res, gpointer user_data)
        {
            std::unique_ptr<AiCallCtx> ctx(static_cast<AiCallCtx*>(user_data));
            GError* err = nullptr;
            GBytes* bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), res, &err);

            GObject* page_obj = static_cast<GObject*>(g_weak_ref_get(&ctx->page_ref));
            if (!page_obj)
            {
                if (bytes) g_bytes_unref(bytes);
                if (err) g_error_free(err);
                return;
            }
            struct ObjUnref { GObject* o; ~ObjUnref() { if (o) g_object_unref(o); } } guard{page_obj};
            auto* priv = GNC_PLUGIN_PAGE_RETIREMENT_GET_PRIVATE(GNC_PLUGIN_PAGE_RETIREMENT(page_obj));
            if (!priv || !priv->root_widget)
            {
                if (bytes) g_bytes_unref(bytes);
                if (err) g_error_free(err);
                return;
            }
        """,
    ),
    (
        "ui: on_ai_refresh_models_clicked ai_models_cancel & GWeakRef",
        """
        auto* ctx = new AiCallCtx{priv, provider};
        soup_session_send_and_read_async(priv->soup_session, msg, G_PRIORITY_DEFAULT, nullptr,
                                         on_ai_models_finished, ctx);
        """,
        """
        if (priv->ai_models_cancel)
        {
            g_cancellable_cancel(priv->ai_models_cancel);
            g_object_unref(priv->ai_models_cancel);
        }
        priv->ai_models_cancel = g_cancellable_new();
        auto* ctx = new AiCallCtx(priv->owner_page, provider);
        soup_session_send_and_read_async(priv->soup_session, msg, G_PRIORITY_DEFAULT, priv->ai_models_cancel,
                                         on_ai_models_finished, ctx);
        """,
    ),
    (
        "ui: AiStreamCtx GWeakRef & finish_ai_stream",
        """
        struct AiStreamCtx
        {
            GncPluginPageRetirementPrivate* priv = nullptr;
            AiProvider provider = AiProvider::Ollama;
            GInputStream* stream = nullptr;
            std::string line_buf;
            std::string full_reply;
            std::string user_question;
            bool cleared_thinking = false;
        };

        static void
        finish_ai_stream(std::unique_ptr<AiStreamCtx> ctx, const char* err_msg = nullptr)
        {
            GncPluginPageRetirementPrivate* priv = ctx->priv;
            if (ctx->stream)
                g_object_unref(ctx->stream);
            if (!priv || !priv->root_widget)
                return;
        """,
        """
        struct AiStreamCtx
        {
            GWeakRef page_ref{};
            AiProvider provider = AiProvider::Ollama;
            GInputStream* stream = nullptr;
            std::string line_buf;
            std::string full_reply;
            std::string user_question;
            bool cleared_thinking = false;

            AiStreamCtx(GncPluginPageRetirement* page, AiProvider p) : provider(p)
            {
                g_weak_ref_init(&page_ref, page);
            }
            ~AiStreamCtx()
            {
                g_weak_ref_clear(&page_ref);
            }
            AiStreamCtx(const AiStreamCtx&) = delete;
            AiStreamCtx& operator=(const AiStreamCtx&) = delete;
        };

        static void
        finish_ai_stream(std::unique_ptr<AiStreamCtx> ctx, const char* err_msg = nullptr)
        {
            if (ctx->stream)
            {
                g_object_unref(ctx->stream);
                ctx->stream = nullptr;
            }
            GObject* page_obj = static_cast<GObject*>(g_weak_ref_get(&ctx->page_ref));
            if (!page_obj)
                return;
            struct ObjUnref { GObject* o; ~ObjUnref() { if (o) g_object_unref(o); } } guard{page_obj};
            auto* priv = GNC_PLUGIN_PAGE_RETIREMENT_GET_PRIVATE(GNC_PLUGIN_PAGE_RETIREMENT(page_obj));
            if (!priv || !priv->root_widget)
                return;
        """,
    ),
    (
        "ui: on_ai_stream_read GWeakRef",
        """
        static void
        on_ai_stream_read(GObject* source, GAsyncResult* res, gpointer user_data)
        {
            std::unique_ptr<AiStreamCtx> ctx(static_cast<AiStreamCtx*>(user_data));
            GncPluginPageRetirementPrivate* priv = ctx->priv;
            GError* err = nullptr;
            GBytes* bytes = g_input_stream_read_bytes_finish(G_INPUT_STREAM(source), res, &err);

            if (!priv || !priv->root_widget)
            {
                if (bytes) g_bytes_unref(bytes);
                if (err) g_error_free(err);
                return;
            }
        """,
        """
        static void
        on_ai_stream_read(GObject* source, GAsyncResult* res, gpointer user_data)
        {
            std::unique_ptr<AiStreamCtx> ctx(static_cast<AiStreamCtx*>(user_data));
            GError* err = nullptr;
            GBytes* bytes = g_input_stream_read_bytes_finish(G_INPUT_STREAM(source), res, &err);

            GObject* page_obj = static_cast<GObject*>(g_weak_ref_get(&ctx->page_ref));
            if (!page_obj)
            {
                if (ctx->stream) { g_object_unref(ctx->stream); ctx->stream = nullptr; }
                if (bytes) g_bytes_unref(bytes);
                if (err) g_error_free(err);
                return;
            }
            struct ObjUnref { GObject* o; ~ObjUnref() { if (o) g_object_unref(o); } } guard{page_obj};
            auto* priv = GNC_PLUGIN_PAGE_RETIREMENT_GET_PRIVATE(GNC_PLUGIN_PAGE_RETIREMENT(page_obj));
            if (!priv || !priv->root_widget)
            {
                if (ctx->stream) { g_object_unref(ctx->stream); ctx->stream = nullptr; }
                if (bytes) g_bytes_unref(bytes);
                if (err) g_error_free(err);
                return;
            }
        """,
    ),
    (
        "ui: on_ai_gemini_finished GWeakRef",
        """
        static void
        on_ai_gemini_finished(GObject* source, GAsyncResult* res, gpointer user_data)
        {
            std::unique_ptr<AiStreamCtx> ctx(static_cast<AiStreamCtx*>(user_data));
            GncPluginPageRetirementPrivate* priv = ctx->priv;
            GError* err = nullptr;
            GBytes* bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), res, &err);

            if (!priv || !priv->root_widget)
            {
                if (bytes) g_bytes_unref(bytes);
                if (err) g_error_free(err);
                return;
            }
        """,
        """
        static void
        on_ai_gemini_finished(GObject* source, GAsyncResult* res, gpointer user_data)
        {
            std::unique_ptr<AiStreamCtx> ctx(static_cast<AiStreamCtx*>(user_data));
            GError* err = nullptr;
            GBytes* bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), res, &err);

            GObject* page_obj = static_cast<GObject*>(g_weak_ref_get(&ctx->page_ref));
            if (!page_obj)
            {
                if (bytes) g_bytes_unref(bytes);
                if (err) g_error_free(err);
                return;
            }
            struct ObjUnref { GObject* o; ~ObjUnref() { if (o) g_object_unref(o); } } guard{page_obj};
            auto* priv = GNC_PLUGIN_PAGE_RETIREMENT_GET_PRIVATE(GNC_PLUGIN_PAGE_RETIREMENT(page_obj));
            if (!priv || !priv->root_widget)
            {
                if (bytes) g_bytes_unref(bytes);
                if (err) g_error_free(err);
                return;
            }
        """,
    ),
    (
        "ui: on_ai_send_opened GWeakRef",
        """
        static void
        on_ai_send_opened(GObject* source, GAsyncResult* res, gpointer user_data)
        {
            std::unique_ptr<AiStreamCtx> ctx(static_cast<AiStreamCtx*>(user_data));
            GncPluginPageRetirementPrivate* priv = ctx->priv;
            GError* err = nullptr;
            GInputStream* in_stream = soup_session_send_finish(SOUP_SESSION(source), res, &err);

            if (!priv || !priv->root_widget)
            {
                if (in_stream) g_object_unref(in_stream);
                if (err) g_error_free(err);
                return;
            }
        """,
        """
        static void
        on_ai_send_opened(GObject* source, GAsyncResult* res, gpointer user_data)
        {
            std::unique_ptr<AiStreamCtx> ctx(static_cast<AiStreamCtx*>(user_data));
            GError* err = nullptr;
            GInputStream* in_stream = soup_session_send_finish(SOUP_SESSION(source), res, &err);

            GObject* page_obj = static_cast<GObject*>(g_weak_ref_get(&ctx->page_ref));
            if (!page_obj)
            {
                if (in_stream) g_object_unref(in_stream);
                if (err) g_error_free(err);
                return;
            }
            struct ObjUnref { GObject* o; ~ObjUnref() { if (o) g_object_unref(o); } } guard{page_obj};
            auto* priv = GNC_PLUGIN_PAGE_RETIREMENT_GET_PRIVATE(GNC_PLUGIN_PAGE_RETIREMENT(page_obj));
            if (!priv || !priv->root_widget)
            {
                if (in_stream) g_object_unref(in_stream);
                if (err) g_error_free(err);
                return;
            }
        """,
    ),
    (
        "ui: send_ai_prompt AiStreamCtx constructor",
        """
        auto* ctx = new AiStreamCtx{priv, provider};
        ctx->user_question = user_question;
        """,
        """
        auto* ctx = new AiStreamCtx(priv->owner_page, provider);
        ctx->user_question = user_question;
        """,
    ),
    (
        "ui: on_remove_event_clicked hidden index",
        """
        if (gtk_tree_selection_get_selected(sel, &model, &iter))
        {
            gint age = 0;
            gchar* name = nullptr;
            gtk_tree_model_get(model, &iter, 0, &age, 1, &name, -1);
            int idx = -1;
            for (size_t i = 0; i < priv->events.size(); ++i)
            {
                if (priv->events[i].age == age && name && priv->events[i].name == name)
                {
                    idx = static_cast<int>(i);
                    break;
                }
            }
            g_free(name);
            if (idx >= 0 && idx < static_cast<int>(priv->events.size()))
            {
                priv->events.erase(priv->events.begin() + idx);
                sync_event_store(priv);
                run_planner(priv);
            }
        }
        """,
        """
        if (gtk_tree_selection_get_selected(sel, &model, &iter))
        {
            gint idx = -1;
            gtk_tree_model_get(model, &iter, 4, &idx, -1);
            if (idx >= 0 && idx < static_cast<int>(priv->events.size()))
            {
                priv->events.erase(priv->events.begin() + idx);
                sync_event_store(priv);
                run_planner(priv);
            }
        }
        """,
    ),
    (
        "ui: on_owner_edited callback",
        """
        static GtkSpinButton*
        add_spin_row(GtkGrid* grid, int& row, const char* label_txt,
        """,
        """
        static void
        on_owner_edited(GtkCellRendererText*, gchar* path_str, gchar* new_text, gpointer user_data)
        {
            auto* priv = static_cast<GncPluginPageRetirementPrivate*>(user_data);
            GtkTreePath* sort_path = gtk_tree_path_new_from_string(path_str);
            GtkTreeIter sort_iter;
            GtkTreeModel* top_model = priv->acct_sort ? GTK_TREE_MODEL(priv->acct_sort) : GTK_TREE_MODEL(priv->acct_filter);
            if (gtk_tree_model_get_iter(top_model, &sort_iter, sort_path))
            {
                GtkTreeIter filt_iter;
                if (priv->acct_sort)
                    gtk_tree_model_sort_convert_iter_to_child_iter(priv->acct_sort, &filt_iter, &sort_iter);
                else
                    filt_iter = sort_iter;
                GtkTreeIter child_iter;
                gtk_tree_model_filter_convert_iter_to_child_iter(priv->acct_filter, &child_iter, &filt_iter);
                int orig_idx = -1;
                gtk_tree_model_get(GTK_TREE_MODEL(priv->acct_store), &child_iter, ACCT_COL_ORIG_IDX, &orig_idx, -1);
                const bool is_sp = (g_strcmp0(new_text, "Spouse") == 0);
                if (orig_idx >= 0 && orig_idx < static_cast<int>(priv->accounts.size()))
                    priv->accounts[static_cast<size_t>(orig_idx)].spouse_owned = is_sp;
                gtk_list_store_set(priv->acct_store, &child_iter, ACCT_COL_OWNER_STR, is_sp ? "Spouse" : "Primary", -1);
                update_bucket_summary_label(priv);
                run_planner(priv);
            }
            gtk_tree_path_free(sort_path);
        }

        static GtkSpinButton*
        add_spin_row(GtkGrid* grid, int& row, const char* label_txt,
        """,
    ),
    (
        "ui: store priv->btn_run",
        """
        GtkWidget* btn_run = gtk_button_new_with_label(_("Run Optimization"));
        gtk_style_context_add_class(gtk_widget_get_style_context(btn_run), "suggested-action");
        """,
        """
        GtkWidget* btn_run = gtk_button_new_with_label(_("Run Optimization"));
        priv->btn_run = btn_run;
        gtk_style_context_add_class(gtk_widget_get_style_context(btn_run), "suggested-action");
        """,
    ),
    (
        "ui: Market/Tax tab ACA HH size & Rule of 55 controls",
        """
        priv->chk_aca_cliff = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Enforce 400% FPL ACA Cliff")));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_aca_cliff), TRUE);
        gtk_grid_attach(g_mkt, GTK_WIDGET(priv->chk_aca_cliff), 0, r3++, 2, 1);
        """,
        """
        priv->chk_aca_cliff = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Enforce 400% FPL ACA Cliff")));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_aca_cliff), TRUE);
        gtk_grid_attach(g_mkt, GTK_WIDGET(priv->chk_aca_cliff), 0, r3++, 2, 1);
        priv->spin_aca_hh_size = add_spin_row(g_mkt, r3, _("ACA Household Size (0=auto)"), 0, 12, 1, 0);
        priv->chk_early_penalty = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Model 10% Pre-59.5 Early Penalty")));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_early_penalty), TRUE);
        gtk_grid_attach(g_mkt, GTK_WIDGET(priv->chk_early_penalty), 0, r3++, 2, 1);
        priv->chk_rule_of_55 = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Primary Rule of 55 Exempt (>=55)")));
        gtk_grid_attach(g_mkt, GTK_WIDGET(priv->chk_rule_of_55), 0, r3++, 2, 1);
        priv->chk_sp_rule_of_55 = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Spouse Rule of 55 Exempt (>=55)")));
        gtk_grid_attach(g_mkt, GTK_WIDGET(priv->chk_sp_rule_of_55), 0, r3++, 2, 1);
        """,
    ),
    (
        "ui: event_store 5 columns",
        """
        priv->event_store = gtk_list_store_new(4, G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
        """,
        """
        priv->event_store = gtk_list_store_new(5, G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT);
        """,
    ),
    (
        "ui: acct_store 7 columns",
        """
        priv->acct_store = gtk_list_store_new(NUM_ACCT_COLS,
            G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT, G_TYPE_INT);
        """,
        """
        priv->acct_store = gtk_list_store_new(NUM_ACCT_COLS,
            G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT, G_TYPE_INT, G_TYPE_STRING);
        """,
    ),
    (
        "ui: Account Mapping Owner column",
        """
        GtkTreeViewColumn* bkt_col = gtk_tree_view_column_new_with_attributes(
            _("Tax Bucket (Click to Override)"), combo_rend, "text", ACCT_COL_BUCKET_STR, nullptr);
        gtk_tree_view_column_set_sort_column_id(bkt_col, ACCT_COL_BUCKET_STR);
        gtk_tree_view_append_column(GTK_TREE_VIEW(acct_tv), bkt_col);
        """,
        """
        GtkTreeViewColumn* bkt_col = gtk_tree_view_column_new_with_attributes(
            _("Tax Bucket (Click to Override)"), combo_rend, "text", ACCT_COL_BUCKET_STR, nullptr);
        gtk_tree_view_column_set_sort_column_id(bkt_col, ACCT_COL_BUCKET_STR);
        gtk_tree_view_append_column(GTK_TREE_VIEW(acct_tv), bkt_col);

        GtkListStore* owner_model = gtk_list_store_new(1, G_TYPE_STRING);
        for (const char* lbl : {"Primary", "Spouse"})
        {
            GtkTreeIter it;
            gtk_list_store_append(owner_model, &it);
            gtk_list_store_set(owner_model, &it, 0, lbl, -1);
        }
        GtkCellRenderer* owner_rend = gtk_cell_renderer_combo_new();
        g_object_set(owner_rend, "model", owner_model, "text-column", 0,
                     "editable", TRUE, "has-entry", FALSE, nullptr);
        g_object_unref(owner_model);
        g_signal_connect(owner_rend, "edited", G_CALLBACK(on_owner_edited), priv);
        GtkTreeViewColumn* owner_col = gtk_tree_view_column_new_with_attributes(
            _("Owner"), owner_rend, "text", ACCT_COL_OWNER_STR, nullptr);
        gtk_tree_view_column_set_sort_column_id(owner_col, ACCT_COL_OWNER_STR);
        gtk_tree_view_append_column(GTK_TREE_VIEW(acct_tv), owner_col);
        """,
    ),
    (
        "ui: destroy_widget cancel plan_cancel & ai_models_cancel",
        """
        if (priv->ai_cancel)
        {
            g_cancellable_cancel(priv->ai_cancel);
            g_object_unref(priv->ai_cancel);
            priv->ai_cancel = nullptr;
        }
        """,
        """
        if (priv->plan_cancel)
        {
            g_cancellable_cancel(priv->plan_cancel);
            g_object_unref(priv->plan_cancel);
            priv->plan_cancel = nullptr;
        }
        if (priv->ai_cancel)
        {
            g_cancellable_cancel(priv->ai_cancel);
            g_object_unref(priv->ai_cancel);
            priv->ai_cancel = nullptr;
        }
        if (priv->ai_models_cancel)
        {
            g_cancellable_cancel(priv->ai_models_cancel);
            g_object_unref(priv->ai_models_cancel);
            priv->ai_models_cancel = nullptr;
        }
        """,
    ),
]


def process_file(path: Path, edits: list[tuple[str, str, str]]) -> tuple[str, list[str]]:
    raw = path.read_text(encoding="utf-8")
    newline = "\r\n" if "\r\n" in raw else "\n"
    lines = raw.splitlines()
    applied = []
    for label, old_b, new_b in edits:
        lines = replace_block(lines, old_b, new_b, label)
        applied.append(label)
    return newline.join(lines) + newline, applied


def main() -> int:
    parser = argparse.ArgumentParser(description="Apply Owl bug fixes and enhancements cleanly.")
    parser.add_argument("--dry-run", action="store_true", help="Verify all matches without writing files.")
    parser.add_argument("--repo", default=".", help="Path to gnucash_plus_owl repository root.")
    args = parser.parse_args()

    root = Path(args.repo).resolve()
    targets = [
        (root / "gnucash/gnome/gnc-retirement-engine.hpp", HPP_EDITS),
        (root / "gnucash/gnome/gnc-retirement-engine.cpp", ENGINE_CPP_EDITS),
        (root / "gnucash/gnome/gnc-plugin-page-retirement.cpp", UI_CPP_EDITS),
    ]

    results = []
    for path, edits in targets:
        if not path.is_file():
            print(f"ERROR: Missing file: {path}", file=sys.stderr)
            return 1
        try:
            new_text, applied = process_file(path, edits)
            results.append((path, new_text, applied))
            print(f"OK: {path.relative_to(root)} ({len(applied)}/{len(edits)} edits matched)")
        except Exception as exc:
            print(f"ERROR in {path.relative_to(root)}: {exc}", file=sys.stderr)
            return 1

    if args.dry_run:
        print("\nDry run succeeded: all edits matched cleanly. No files were modified.")
        return 0

    for path, new_text, _ in results:
        path.write_text(new_text, encoding="utf-8", newline="")
    print("\nAll edits applied successfully. Run `git diff --stat` and rebuild with Ninja.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
