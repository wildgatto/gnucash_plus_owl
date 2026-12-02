/********************************************************************
 * gtest-dashboard-engine.cpp -- Unit tests for Unified Home        *
 * Dashboard, Cashflow Sankey, and Subscription / Bill Radar.       *
 ********************************************************************/

#include <gtest/gtest.h>
#include "gnc-dashboard-engine.hpp"

using namespace gnc::dashboard;

TEST(DashboardEngine, PayeeNormalization)
{
    EXPECT_EQ(normalize_payee_name("POS DEBIT-DC 3355 NETFLIX.COM 866-579-7172"), "netflix");
    EXPECT_EQ(normalize_payee_name("ACH AUTOPAY FRONTIER COMM #9921"), "frontier comm");
    EXPECT_EQ(normalize_payee_name("Spotify USA"), "spotify usa");
}

TEST(DashboardEngine, CashflowSankeyConservation)
{
    int64_t t1 = ymd_to_epoch(2026, 11, 5);
    int64_t t2 = ymd_to_epoch(2026, 11, 15);
    std::vector<LedgerTxn> txns = {
        {t1, "Payroll", "Salary", 8000.0, true, false},
        {t1, "IRS", "Federal Tax", 1200.0, false, true},
        {t2, "Publix", "Groceries", 900.0, false, false},
        {t2, "Duke Energy", "Utilities", 300.0, false, false},
        {t2, "Dining Out", "Dining", 400.0, false, false},
    };

    auto sk = compute_cashflow_sankey(txns, ymd_to_epoch(2026, 11, 1), ymd_to_epoch(2026, 11, 30), 6);
    EXPECT_DOUBLE_EQ(sk.total_income, 8000.0);
    EXPECT_DOUBLE_EQ(sk.total_taxes, 1200.0);
    EXPECT_DOUBLE_EQ(sk.total_expenses, 1600.0);
    EXPECT_DOUBLE_EQ(sk.net_savings, 5200.0);
    EXPECT_NEAR(sk.savings_rate_pct, 65.0, 0.01);

    double right_sum = 0.0;
    for (const auto& nd : sk.right_nodes)
        right_sum += nd.amount;
    EXPECT_DOUBLE_EQ(right_sum, sk.total_income);
}

TEST(DashboardEngine, CategoryVarianceMoM)
{
    std::vector<LedgerTxn> txns = {
        {ymd_to_epoch(2026, 8, 10), "Publix", "Groceries", 600.0, false, false},
        {ymd_to_epoch(2026, 9, 10), "Publix", "Groceries", 600.0, false, false},
        {ymd_to_epoch(2026, 10, 10), "Publix", "Groceries", 600.0, false, false},
        {ymd_to_epoch(2026, 11, 10), "Publix", "Groceries", 750.0, false, false},
    };

    auto rows = compute_category_variance(txns, 2026, 11);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].category, "Groceries");
    EXPECT_DOUBLE_EQ(rows[0].current_month, 750.0);
    EXPECT_DOUBLE_EQ(rows[0].prev_month, 600.0);
    EXPECT_DOUBLE_EQ(rows[0].avg_3m, 600.0);
    EXPECT_DOUBLE_EQ(rows[0].delta_vs_prev, 150.0);
    EXPECT_NEAR(rows[0].pct_change, 25.0, 0.01);
}

TEST(DashboardEngine, RecurringBillDetectionPriceHikeAndSafeToSpend)
{
    int64_t as_of = ymd_to_epoch(2026, 12, 2);
    std::vector<LedgerTxn> txns = {
        // Monthly streaming with a 15% price hike in November
        {ymd_to_epoch(2026, 8, 15), "NETFLIX.COM 111", "Streaming", 15.49, false, false},
        {ymd_to_epoch(2026, 9, 15), "NETFLIX.COM 222", "Streaming", 15.49, false, false},
        {ymd_to_epoch(2026, 10, 15), "NETFLIX.COM 333", "Streaming", 15.49, false, false},
        {ymd_to_epoch(2026, 11, 15), "NETFLIX.COM 444", "Streaming", 17.99, false, false},

        // Steady monthly internet bill
        {ymd_to_epoch(2026, 9, 20), "FRONTIER COMM", "Internet", 75.00, false, false},
        {ymd_to_epoch(2026, 10, 20), "FRONTIER COMM", "Internet", 75.00, false, false},
        {ymd_to_epoch(2026, 11, 20), "FRONTIER COMM", "Internet", 75.00, false, false},

        // Random irregular purchases (should NOT be detected as recurring)
        {ymd_to_epoch(2026, 9, 2), "HOME DEPOT", "Home", 42.00, false, false},
        {ymd_to_epoch(2026, 9, 19), "HOME DEPOT", "Home", 310.00, false, false},
        {ymd_to_epoch(2026, 11, 28), "HOME DEPOT", "Home", 18.00, false, false},
    };

    auto bills = detect_recurring_bills(txns, as_of, 3.0);
    ASSERT_EQ(bills.size(), 2u);

    // Price-hiked bill is sorted first
    EXPECT_TRUE(bills[0].price_hiked);
    EXPECT_EQ(bills[0].cadence, BillCadence::Monthly);
    EXPECT_NEAR(bills[0].latest_amount, 17.99, 0.01);
    EXPECT_GT(bills[0].hike_pct, 15.0);

    EXPECT_FALSE(bills[1].price_hiked);
    EXPECT_NEAR(bills[1].latest_amount, 75.00, 0.01);

    auto proj = project_safe_to_spend(2500.0, bills, as_of, 90);
    EXPECT_NEAR(proj.bills_30d, 17.99 + 75.00, 0.05);
    EXPECT_NEAR(proj.safe_30d, 2500.0 - (17.99 + 75.00), 0.05);
    EXPECT_GT(proj.bills_90d, proj.bills_60d);
    EXPECT_GT(proj.bills_60d, proj.bills_30d);
    EXPECT_EQ(proj.daily_balances.size(), 91u);
}
