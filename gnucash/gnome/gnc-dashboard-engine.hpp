/********************************************************************
 * gnc-dashboard-engine.hpp -- Pure C++17 analytics engine for the  *
 * GnuCash + Owl Unified Home Dashboard, Cashflow Sankey, and       *
 * Subscription / Recurring Bill Radar & Safe-to-Spend Calendar.    *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#ifndef GNC_DASHBOARD_ENGINE_HPP
#define GNC_DASHBOARD_ENGINE_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace gnc::dashboard {

struct LedgerTxn
{
    int64_t post_epoch = 0;   // Unix seconds
    std::string payee;        // Transaction description
    std::string category;     // Leaf or top-level expense/income category
    double amount = 0.0;      // Positive magnitude ($); sign determined by is_income
    bool is_income = false;   // true = Income, false = Expense
    bool is_tax = false;      // true = Tax expense bucket (for Sankey separation)
};

struct MonthlyNetWorthPoint
{
    int year = 0;
    int month = 0;            // 1..12
    std::string label;        // e.g. "2026-11"
    double assets = 0.0;
    double liabilities = 0.0;
    double net_worth = 0.0;
};

struct CategoryVarianceRow
{
    std::string category;
    double current_month = 0.0;
    double prev_month = 0.0;
    double avg_3m = 0.0;
    double delta_vs_prev = 0.0;
    double pct_change = 0.0;  // 0..100+ (0 if prev_month == 0)
};

struct SankeyNode
{
    std::string label;
    double amount = 0.0;
    int group = 0;            // 0=Income, 1=Taxes, 2=Expense, 3=Savings, 4=Deficit
};

struct SankeySummary
{
    double total_income = 0.0;
    double total_taxes = 0.0;
    double total_expenses = 0.0; // Non-tax expenses
    double net_savings = 0.0;    // income - taxes - expenses (can be negative)
    double savings_rate_pct = 0.0;
    std::vector<SankeyNode> right_nodes;
};

enum class BillCadence
{
    Weekly = 0,
    BiWeekly = 1,
    Monthly = 2,
    Quarterly = 3,
    Annual = 4
};

struct RecurringBill
{
    std::string payee;
    std::string normalized_key;
    std::string category;
    BillCadence cadence = BillCadence::Monthly;
    int cadence_days = 30;
    double latest_amount = 0.0;
    double prev_amount = 0.0;
    double avg_amount = 0.0;
    bool price_hiked = false;
    double hike_pct = 0.0;
    int64_t last_epoch = 0;
    int64_t next_due_epoch = 0;
    int occurrences = 0;
    double annualized_cost = 0.0;
};

struct UpcomingBillEvent
{
    int64_t due_epoch = 0;
    int days_from_now = 0;
    std::string payee;
    std::string category;
    double amount = 0.0;
    double projected_checking_after = 0.0;
};

struct SafeToSpendProjection
{
    double starting_checking = 0.0;
    double bills_30d = 0.0;
    double bills_60d = 0.0;
    double bills_90d = 0.0;
    double safe_30d = 0.0;
    double safe_60d = 0.0;
    double safe_90d = 0.0;
    double min_projected_balance = 0.0;
    std::vector<UpcomingBillEvent> upcoming_events;
    std::vector<double> daily_balances; // size = horizon_days + 1 (day 0..horizon_days)
};

/** Normalize a raw bank/OFX payee description for recurring-merchant grouping. */
std::string normalize_payee_name(const std::string& raw);

/** Human-readable label for a BillCadence. */
const char* cadence_label(BillCadence c) noexcept;

/** Compute Month-over-Month spending variance by expense category. */
std::vector<CategoryVarianceRow> compute_category_variance(
    const std::vector<LedgerTxn>& txns,
    int cur_year,
    int cur_month);

/** Compute Cashflow Sankey summary (Income -> Taxes, Top Expense Categories, Net Savings). */
SankeySummary compute_cashflow_sankey(
    const std::vector<LedgerTxn>& txns,
    int64_t start_epoch,
    int64_t end_epoch,
    size_t max_expense_nodes = 6);

/** Auto-detect recurring bills/subscriptions and flag recent price hikes. */
std::vector<RecurringBill> detect_recurring_bills(
    const std::vector<LedgerTxn>& txns,
    int64_t as_of_epoch,
    double hike_threshold_pct = 3.0);

/** Project 30/60/90-day Safe-to-Spend checking balance and upcoming bill calendar. */
SafeToSpendProjection project_safe_to_spend(
    double starting_checking,
    const std::vector<RecurringBill>& bills,
    int64_t as_of_epoch,
    int horizon_days = 90);

/** Convert Unix epoch seconds to UTC (year, month 1..12, day 1..31). */
void epoch_to_ymd(int64_t epoch, int& out_year, int& out_month, int& out_day) noexcept;

/** Convert UTC (year, month 1..12, day 1..31) to Unix epoch seconds (noon UTC). */
int64_t ymd_to_epoch(int year, int month, int day) noexcept;

} // namespace gnc::dashboard

#endif // GNC_DASHBOARD_ENGINE_HPP
