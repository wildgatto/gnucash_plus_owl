/********************************************************************
 * gnc-flex-budget-engine.hpp -- Pure C++17 analytics engine for    *
 * Flex, Fixed, and Rollover (Sinking Fund) Budgeting.              *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#ifndef GNC_FLEX_BUDGET_ENGINE_HPP
#define GNC_FLEX_BUDGET_ENGINE_HPP

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace gnc::budget {

enum class BudgetBucketType
{
    Fixed = 0,    // Fixed monthly bills (mortgage, utilities, insurance)
    Flexible = 1, // Unified discretionary Flex Pool (groceries, dining, shopping)
    Rollover = 2  // Sinking fund with month-to-month balance rollover (travel, auto, medical)
};

struct BudgetCategoryRule
{
    std::string id;
    std::string account_pattern; // Substring/full-name match against GnuCash expense account
    std::string display_name;
    BudgetBucketType bucket_type = BudgetBucketType::Flexible;
    double monthly_budget = 0.0;
    double initial_rollover = 0.0; // Starting rollover seed before lookback window
    double rollover_cap = 0.0;     // 0.0 = uncapped
};

struct BudgetLedgerTxn
{
    int64_t post_epoch = 0;
    std::string account_name;
    std::string payee;
    double amount = 0.0; // Positive = expense (or income if is_income=true)
    bool is_income = false;
};

struct CategoryMonthStatus
{
    BudgetCategoryRule rule;
    double rollover_in = 0.0;
    double monthly_budget = 0.0;
    double available = 0.0;
    double spent = 0.0;
    double remaining = 0.0;
    double rollover_out = 0.0;
    double pct_used = 0.0;
    bool over_budget = false;
};

struct FlexBudgetSummary
{
    int year = 0;
    int month = 0;
    int days_in_month = 30;
    int day_of_month = 1;
    int days_remaining = 30;

    double monthly_income = 0.0;

    double fixed_budgeted = 0.0;
    double fixed_spent = 0.0;
    double fixed_remaining = 0.0;

    double flex_budgeted = 0.0;
    double flex_spent = 0.0;
    double flex_remaining = 0.0;
    double flex_daily_allowance = 0.0;

    double rollover_budgeted = 0.0;
    double rollover_available = 0.0;
    double rollover_spent = 0.0;
    double rollover_balance_end = 0.0;

    double unbudgeted_spent = 0.0;
    double total_budgeted = 0.0;
    double total_spent = 0.0;
    double net_cashflow_left = 0.0;

    std::vector<CategoryMonthStatus> categories;
    std::vector<std::pair<std::string, double>> unbudgeted_categories;
};

/** Human-readable label for a BudgetBucketType. */
const char* bucket_type_label(BudgetBucketType bt) noexcept;

/** Number of days in (year, month 1..12). */
int days_in_month(int year, int month) noexcept;

/** Auto-suggest Fixed/Flexible/Rollover bucket type from an expense account name. */
BudgetBucketType suggest_bucket_type(const std::string& account_name);

/** Find the best matching rule index (-1 if none) by longest case-insensitive substring match. */
int match_category_rule(
    const std::string& account_name,
    const std::vector<BudgetCategoryRule>& rules);

/** Auto-seed starter budget rules from recent multi-month expense history. */
std::vector<BudgetCategoryRule> seed_rules_from_history(
    const std::vector<BudgetLedgerTxn>& txns,
    int target_year,
    int target_month,
    int lookback_months = 3);

/** Compute full Flex, Fixed, and Rollover budget status for (target_year, target_month). */
FlexBudgetSummary compute_flex_budget(
    const std::vector<BudgetCategoryRule>& rules,
    const std::vector<BudgetLedgerTxn>& txns,
    int target_year,
    int target_month,
    int64_t as_of_epoch,
    int rollover_lookback_months = 6);

/** Serialize/deserialize budget rules to/from JSON. */
std::string serialize_rules_json(const std::vector<BudgetCategoryRule>& rules);
std::vector<BudgetCategoryRule> deserialize_rules_json(const std::string& json_text);

} // namespace gnc::budget

#endif // GNC_FLEX_BUDGET_ENGINE_HPP
