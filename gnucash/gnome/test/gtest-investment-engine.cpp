#include <gtest/gtest.h>
#include "../gnc-investment-engine.hpp"

using namespace gnc::investment;

TEST(InvestmentEngineTest, ClassifiesAssetClassesAndTaxBuckets)
{
    EXPECT_EQ(classify_asset_class("VTI", "Vanguard Total Stock", "Assets:Brokerage:VTI"), AssetClass::UsEquity);
    EXPECT_EQ(classify_asset_class("VXUS", "Vanguard Total Intl", "Assets:Brokerage:VXUS"), AssetClass::IntlEquity);
    EXPECT_EQ(classify_asset_class("BND", "Vanguard Total Bond", "Assets:401k:BND"), AssetClass::FixedIncome);
    EXPECT_EQ(classify_asset_class("VNQ", "Vanguard Real Estate", "Assets:Roth IRA:VNQ"), AssetClass::RealEstate);
    EXPECT_EQ(classify_asset_class("SPAXX", "Fidelity Gov Money Market", "Assets:Brokerage:SPAXX"), AssetClass::CashAndEquiv);
    EXPECT_EQ(classify_asset_class("IBIT", "iShares Bitcoin Trust", "Assets:Brokerage:IBIT"), AssetClass::Alternatives);

    EXPECT_EQ(classify_tax_bucket("Assets:Investments:Taxable:VTI"), TaxBucket::Taxable);
    EXPECT_EQ(classify_tax_bucket("Assets:Retirement:401k:FXAIX"), TaxBucket::TaxDeferred);
    EXPECT_EQ(classify_tax_bucket("Assets:Retirement:Traditional IRA:BND"), TaxBucket::TaxDeferred);
    EXPECT_EQ(classify_tax_bucket("Assets:Retirement:Roth IRA:VTI"), TaxBucket::TaxFree);
    EXPECT_EQ(classify_tax_bucket("Assets:HSA:VTI"), TaxBucket::TaxFree);
}

TEST(InvestmentEngineTest, ComputesFifoLotsFromSplits)
{
    const int64_t day = 86400;
    std::vector<SplitLotInput> splits = {
        {100 * day,  10.0, 1000.0, "Buy 1"},  // $100/sh
        {200 * day,  10.0, 1200.0, "Buy 2"},  // $120/sh
        {300 * day, -15.0, -1950.0, "Sell 15"} // Consumes all 10 of Buy 1 + 5 of Buy 2
    };

    auto lots = compute_fifo_lots_from_splits("Assets:Brokerage:VTI", "VTI", TaxBucket::Taxable, splits, 130.0);
    ASSERT_EQ(lots.size(), 1u);
    EXPECT_NEAR(lots[0].shares, 5.0, 1e-6);
    EXPECT_NEAR(lots[0].cost_basis, 600.0, 1e-6);
    EXPECT_NEAR(lots[0].market_value, 650.0, 1e-6);
    EXPECT_EQ(lots[0].open_epoch, 200 * day);
}

TEST(InvestmentEngineTest, AnalyzesAllocationFeesAndTaxLossHarvesting)
{
    const int64_t day = 86400;
    const int64_t as_of = 1000 * day;

    std::vector<HoldingInput> holdings = {
        {"Assets:Brokerage:VTI", "VTI", "Vanguard Total Stock", 100.0, 250.0, 25000.0, 20000.0, -1.0, -1, -1},
        {"Assets:Brokerage:VXUS", "VXUS", "Vanguard Total Intl", 100.0, 50.0, 5000.0, 6000.0, -1.0, -1, -1},
        {"Assets:401k:BND", "BND", "Vanguard Total Bond", 100.0, 75.0, 7500.0, 8000.0, -1.0, -1, -1},
        {"Assets:Roth IRA:VTI", "VTI", "Vanguard Total Stock", 50.0, 250.0, 12500.0, 9000.0, -1.0, -1, -1}
    };

    std::vector<TaxLotInput> lots = {
        {"Assets:Brokerage:VTI", "VTI", "Lot 1", TaxBucket::Taxable, 500 * day, 100.0, 20000.0, 25000.0, false},
        {"Assets:Brokerage:VXUS", "VXUS", "Lot 2", TaxBucket::Taxable, 800 * day, 100.0, 6000.0, 5000.0, false},
        // 401k loss should NOT be flagged as a taxable harvest candidate
        {"Assets:401k:BND", "BND", "Lot 3", TaxBucket::TaxDeferred, 800 * day, 100.0, 8000.0, 7500.0, false},
        {"Assets:Roth IRA:VTI", "VTI", "Lot 4", TaxBucket::TaxFree, 200 * day, 50.0, 9000.0, 12500.0, false}
    };

    std::vector<LedgerFeeTxn> fees = {
        {as_of - 30 * day, "Expenses:Investment:Advisory Fees", "Wealth Advisor", 150.0}
    };

    TargetAllocation targets;
    targets.pcts = {60.0, 20.0, 20.0, 0.0, 0.0, 0.0, 0.0};

    auto res = analyze_portfolio(holdings, lots, fees, targets, as_of, 100.0);

    EXPECT_NEAR(res.total_market_value, 50000.0, 1e-4);
    EXPECT_NEAR(res.total_cost_basis, 43000.0, 1e-4);
    EXPECT_NEAR(res.total_unrealized_gain, 7000.0, 1e-4);

    EXPECT_NEAR(res.taxable_value, 30000.0, 1e-4);
    EXPECT_NEAR(res.tax_deferred_value, 7500.0, 1e-4);
    EXPECT_NEAR(res.tax_free_value, 12500.0, 1e-4);

    // US Equity = 37,500 / 50,000 = 75% vs target 60% => drift +15%, rebalance -$7,500
    EXPECT_NEAR(res.asset_allocation[static_cast<size_t>(AssetClass::UsEquity)].actual_pct, 75.0, 1e-4);
    EXPECT_NEAR(res.asset_allocation[static_cast<size_t>(AssetClass::UsEquity)].drift_pct, 15.0, 1e-4);
    EXPECT_NEAR(res.asset_allocation[static_cast<size_t>(AssetClass::UsEquity)].rebalance_dollars, -7500.0, 1e-4);

    // Harvestable loss: only VXUS (-$1,000) in Taxable; BND (-$500) in 401k excluded
    EXPECT_EQ(res.harvest_candidate_count, 1);
    EXPECT_NEAR(res.harvestable_loss_total, 1000.0, 1e-4);

    // ST vs LT gains: Lot 1 (500d LT: +5000), Lot 4 (800d LT: +3500) => LT = +8500
    // Lot 2 (200d ST: -1000), Lot 3 (200d ST: -500) => ST = -1500
    EXPECT_NEAR(res.lt_unrealized_gain, 8500.0, 1e-4);
    EXPECT_NEAR(res.st_unrealized_gain, -1500.0, 1e-4);

    // Fee drag: VTI ($37,500 * 3 bps = $11.25) + VXUS ($5,000 * 7 bps = $3.50) + BND ($7,500 * 3 bps = $2.25) = $17.00
    // Plus $150 explicit advisory fee => $167.00
    EXPECT_NEAR(res.total_estimated_er_dollars, 17.0, 1e-4);
    EXPECT_NEAR(res.explicit_fees_12m, 150.0, 1e-4);
    EXPECT_NEAR(res.total_annual_fee_drag, 167.0, 1e-4);
}
