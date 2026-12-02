/********************************************************************
 * gnc-investment-engine.hpp -- Pure C++17 analytics engine for     *
 * Investment Asset Allocation, Fee Drag, and Tax-Lot / Harvesting. *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#ifndef GNC_INVESTMENT_ENGINE_HPP
#define GNC_INVESTMENT_ENGINE_HPP

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace gnc::investment {

enum class AssetClass
{
    UsEquity = 0,
    IntlEquity = 1,
    FixedIncome = 2,
    RealEstate = 3,
    CashAndEquiv = 4,
    Alternatives = 5,
    Other = 6,
    Count = 7
};

enum class TaxBucket
{
    Taxable = 0,
    TaxDeferred = 1,
    TaxFree = 2,
    Count = 3
};

struct HoldingInput
{
    std::string account_name;
    std::string symbol;
    std::string commodity_name;
    double shares = 0.0;
    double latest_price = 0.0;
    double market_value = 0.0;
    double cost_basis = 0.0;
    double annual_fee_bps = -1.0; // < 0 means auto-estimate from symbol
    int asset_class_override = -1; // < 0 means auto-classify
    int tax_bucket_override = -1;  // < 0 means auto-classify
};

struct HoldingSummary
{
    std::string account_name;
    std::string symbol;
    std::string commodity_name;
    AssetClass asset_class = AssetClass::Other;
    TaxBucket tax_bucket = TaxBucket::Taxable;
    double shares = 0.0;
    double latest_price = 0.0;
    double market_value = 0.0;
    double cost_basis = 0.0;
    double unrealized_gain = 0.0;
    double unrealized_gain_pct = 0.0;
    double weight_pct = 0.0;
    double annual_fee_bps = 0.0;
    double annual_fee_dollars = 0.0;
};

struct SplitLotInput
{
    int64_t post_epoch = 0;
    double shares_delta = 0.0; // >0 buy/transfer-in, <0 sell/transfer-out
    double value_delta = 0.0;  // cost paid (>0 on buy)
    std::string memo;
};

struct TaxLotInput
{
    std::string account_name;
    std::string symbol;
    std::string lot_title;
    TaxBucket tax_bucket = TaxBucket::Taxable;
    int64_t open_epoch = 0;
    double shares = 0.0;
    double cost_basis = 0.0;
    double market_value = 0.0;
    bool is_closed = false;
};

struct TaxLotRow
{
    std::string account_name;
    std::string symbol;
    std::string lot_title;
    TaxBucket tax_bucket = TaxBucket::Taxable;
    int64_t open_epoch = 0;
    int holding_days = 0;
    bool is_long_term = false;
    int days_until_lt = 0;
    double shares = 0.0;
    double cost_basis = 0.0;
    double market_value = 0.0;
    double unrealized_gain = 0.0;
    double unrealized_gain_pct = 0.0;
    bool harvest_candidate = false; // Taxable & unrealized_gain <= -harvest_threshold
};

struct LedgerFeeTxn
{
    int64_t post_epoch = 0;
    std::string account_name;
    std::string payee;
    double amount = 0.0; // Positive fee dollar amount
};

struct FeeBreakdownRow
{
    std::string source;       // Symbol or fee account/payee
    std::string account_name;
    double market_value = 0.0;
    double er_bps = 0.0;
    double estimated_er_dollars = 0.0;
    double explicit_fees_12m = 0.0;
    double total_annual_drag = 0.0;
};

struct AllocationSlice
{
    std::string label;
    double market_value = 0.0;
    double actual_pct = 0.0;
    double target_pct = 0.0;
    double drift_pct = 0.0;      // actual_pct - target_pct
    double rebalance_dollars = 0.0; // + = buy, - = trim
};

struct TargetAllocation
{
    // Indexed by static_cast<size_t>(AssetClass)
    std::array<double, static_cast<size_t>(AssetClass::Count)> pcts = {
        50.0, // UsEquity
        20.0, // IntlEquity
        20.0, // FixedIncome
        5.0,  // RealEstate
        5.0,  // CashAndEquiv
        0.0,  // Alternatives
        0.0   // Other
    };
};

struct InvestmentDashboardSummary
{
    double total_market_value = 0.0;
    double total_cost_basis = 0.0;
    double total_unrealized_gain = 0.0;
    double total_unrealized_pct = 0.0;

    double taxable_value = 0.0;
    double tax_deferred_value = 0.0;
    double tax_free_value = 0.0;

    double weighted_er_bps = 0.0;
    double total_estimated_er_dollars = 0.0;
    double explicit_fees_12m = 0.0;
    double total_annual_fee_drag = 0.0;

    double st_unrealized_gain = 0.0;
    double lt_unrealized_gain = 0.0;
    double harvestable_loss_total = 0.0; // Positive magnitude of harvestable losses
    int harvest_candidate_count = 0;

    std::vector<HoldingSummary> holdings;
    std::vector<AllocationSlice> asset_allocation;
    std::vector<AllocationSlice> bucket_allocation;
    std::vector<TaxLotRow> tax_lots;
    std::vector<FeeBreakdownRow> fee_rows;
};

/** Human-readable label for an AssetClass. */
const char* asset_class_label(AssetClass ac) noexcept;

/** Human-readable label for a TaxBucket. */
const char* tax_bucket_label(TaxBucket tb) noexcept;

/** Auto-classify a holding into an AssetClass from symbol, commodity name, and account path. */
AssetClass classify_asset_class(
    const std::string& symbol,
    const std::string& commodity_name,
    const std::string& account_name);

/** Auto-classify an account path into a TaxBucket (Taxable, TaxDeferred, TaxFree). */
TaxBucket classify_tax_bucket(const std::string& account_name);

/** Built-in expense ratio heuristic (in basis points, e.g. 3.0 = 0.03%) for common ETFs/funds. */
double default_expense_ratio_bps(
    const std::string& symbol,
    const std::string& commodity_name);

/** Synthesize open FIFO tax lots from chronological splits when explicit GNCLots are absent. */
std::vector<TaxLotInput> compute_fifo_lots_from_splits(
    const std::string& account_name,
    const std::string& symbol,
    TaxBucket tax_bucket,
    const std::vector<SplitLotInput>& splits,
    double latest_price);

/** Run full portfolio allocation, fee drag, and tax-lot harvesting analysis. */
InvestmentDashboardSummary analyze_portfolio(
    const std::vector<HoldingInput>& holdings,
    const std::vector<TaxLotInput>& lots,
    const std::vector<LedgerFeeTxn>& fees_12m,
    const TargetAllocation& targets,
    int64_t as_of_epoch,
    double harvest_loss_threshold = 100.0);

} // namespace gnc::investment

#endif // GNC_INVESTMENT_ENGINE_HPP
