#include <gtest/gtest.h>
#include "../gnc-flex-budget-engine.hpp"

#include <ctime>

using namespace gnc::budget;

namespace {

int64_t make_utc_epoch(int year, int month, int day)
{
    std::tm tm_utc{};
    tm_utc.tm_year = year - 1900;
    tm_utc.tm_mon = month - 1;
    tm_utc.tm_mday = day;
    tm_utc.tm_hour = 12;
    return static_cast<int64_t>(timegm(&tm_utc));
}

} // namespace

TEST(FlexBudgetEngineTest, SuggestsAndMatchesLongestPattern)
{
    EXPECT_EQ(suggest_bucket_type("Expenses:Housing:Mortgage"), BudgetBucketType::Fixed);
    EXPECT_EQ(suggest_bucket_type("Expenses:Travel:Flights"), BudgetBucketType::Rollover);
    EXPECT_EQ(suggest_bucket_type("Expenses:Food:Groceries"), BudgetBucketType::Flexible);

    std::vector<BudgetCategoryRule> rules = {
        {"1", "Expenses:Food", "Food", BudgetBucketType::Flexible, 500.0, 0.0, 0.0},
        {"2", "Expenses:Food:Dining", "Dining", BudgetBucketType::Flexible, 200.0, 0.0, 0.0}
    };

    EXPECT_EQ(match_category_rule("Expenses:Food:Groceries", rules), 0);
    EXPECT_EQ(match_category_rule("Expenses:Food:Dining Out", rules), 1);
    EXPECT_EQ(match_category_rule("Expenses:Auto:Gas", rules), -1);
}

TEST(FlexBudgetEngineTest, ComputesFlexPoolFixedAndMultiMonthRollover)
{
    std::vector<BudgetCategoryRule> rules = {
        {"r1", "Expenses:Mortgage", "Mortgage", BudgetBucketType::Fixed, 2000.0, 0.0, 0.0},
        {"r2", "Expenses:Groceries", "Groceries", BudgetBucketType::Flexible, 600.0, 0.0, 0.0},
        {"r3", "Expenses:Dining", "Dining", BudgetBucketType::Flexible, 300.0, 0.0, 0.0},
        {"r4", "Expenses:Travel", "Travel Fund", BudgetBucketType::Rollover, 200.0, 100.0, 500.0}
    };

    // Lookback = 2 months (Sep, Oct, Nov 2026)
    std::vector<BudgetLedgerTxn> txns = {
        // September: Travel spent $50 => 100(init) + 200 - 50 = 250 rollover_out
        {make_utc_epoch(2026, 9, 10), "Expenses:Travel", "Hotel", 50.0, false},
        // October: Travel spent $0 => 250 + 200 - 0 = 450 rollover_out
        // November (target month, as_of Nov 21 => 10 days remaining incl Nov 21..30):
        {make_utc_epoch(2026, 11, 1), "Income:Salary", "Employer", 6000.0, true},
        {make_utc_epoch(2026, 11, 1), "Expenses:Mortgage", "Bank", 2000.0, false},
        {make_utc_epoch(2026, 11, 5), "Expenses:Groceries", "Publix", 400.0, false},
        {make_utc_epoch(2026, 11, 12), "Expenses:Dining", "Bistro", 350.0, false}, // Over Dining by $50, absorbed by Groceries!
        {make_utc_epoch(2026, 11, 15), "Expenses:Travel", "Airline", 150.0, false}, // 450 + 200 - 150 = 500
        {make_utc_epoch(2026, 11, 18), "Expenses:Hobbies", "Camera", 120.0, false}   // Unbudgeted
    };

    const int64_t as_of = make_utc_epoch(2026, 11, 21);
    auto res = compute_flex_budget(rules, txns, 2026, 11, as_of, 2);

    EXPECT_EQ(res.days_in_month, 30);
    EXPECT_EQ(res.days_remaining, 10);
    EXPECT_NEAR(res.monthly_income, 6000.0, 1e-4);

    // Fixed
    EXPECT_NEAR(res.fixed_budgeted, 2000.0, 1e-4);
    EXPECT_NEAR(res.fixed_spent, 2000.0, 1e-4);
    EXPECT_NEAR(res.fixed_remaining, 0.0, 1e-4);

    // Unified Flex Pool: 600 + 300 = 900 budgeted, 400 + 350 = 750 spent => 150 remaining => $15/day
    EXPECT_NEAR(res.flex_budgeted, 900.0, 1e-4);
    EXPECT_NEAR(res.flex_spent, 750.0, 1e-4);
    EXPECT_NEAR(res.flex_remaining, 150.0, 1e-4);
    EXPECT_NEAR(res.flex_daily_allowance, 15.0, 1e-4);

    // Rollover (Travel): rollover_in = 450, budget = 200, available = 650, spent = 150, out = 500
    ASSERT_EQ(res.categories.size(), 4u);
    EXPECT_NEAR(res.categories[3].rollover_in, 450.0, 1e-4);
    EXPECT_NEAR(res.categories[3].available, 650.0, 1e-4);
    EXPECT_NEAR(res.categories[3].rollover_out, 500.0, 1e-4);

    // Unbudgeted
    EXPECT_NEAR(res.unbudgeted_spent, 120.0, 1e-4);
    ASSERT_EQ(res.unbudgeted_categories.size(), 1u);
    EXPECT_EQ(res.unbudgeted_categories[0].first, "Expenses:Hobbies");
}

TEST(FlexBudgetEngineTest, SerializesAndSeedsFromHistory)
{
    std::vector<BudgetLedgerTxn> txns = {
        {make_utc_epoch(2026, 8, 5), "Expenses:Food:Groceries", "Publix", 600.0, false},
        {make_utc_epoch(2026, 9, 5), "Expenses:Food:Groceries", "Publix", 600.0, false},
        {make_utc_epoch(2026, 10, 5), "Expenses:Food:Groceries", "Publix", 600.0, false}
    };

    auto seeded = seed_rules_from_history(txns, 2026, 11, 3);
    ASSERT_EQ(seeded.size(), 1u);
    EXPECT_EQ(seeded[0].display_name, "Groceries");
    EXPECT_NEAR(seeded[0].monthly_budget, 600.0, 1e-4);

    std::string json = serialize_rules_json(seeded);
    auto restored = deserialize_rules_json(json);
    ASSERT_EQ(restored.size(), 1u);
    EXPECT_EQ(restored[0].account_pattern, seeded[0].account_pattern);
    EXPECT_NEAR(restored[0].monthly_budget, 600.0, 1e-4);
}
