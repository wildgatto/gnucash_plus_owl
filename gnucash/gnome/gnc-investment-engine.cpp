/********************************************************************
 * gnc-investment-engine.cpp -- Pure C++17 analytics engine for     *
 * Investment Asset Allocation, Fee Drag, and Tax-Lot / Harvesting. *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#include "gnc-investment-engine.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <map>
#include <unordered_map>

namespace gnc::investment {

namespace {

std::string to_upper(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string to_lower(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool contains_any(const std::string& haystack, const std::vector<const char*>& needles)
{
    for (const char* n : needles)
    {
        if (haystack.find(n) != std::string::npos)
            return true;
    }
    return false;
}

} // namespace

const char* asset_class_label(AssetClass ac) noexcept
{
    switch (ac)
    {
        case AssetClass::UsEquity:     return "US Equity";
        case AssetClass::IntlEquity:   return "International Equity";
        case AssetClass::FixedIncome:  return "Fixed Income / Bonds";
        case AssetClass::RealEstate:   return "Real Estate / REIT";
        case AssetClass::CashAndEquiv: return "Cash & Money Market";
        case AssetClass::Alternatives: return "Alternatives / Crypto";
        case AssetClass::Other:
        default:                       return "Other";
    }
}

const char* tax_bucket_label(TaxBucket tb) noexcept
{
    switch (tb)
    {
        case TaxBucket::Taxable:     return "Taxable";
        case TaxBucket::TaxDeferred: return "Tax-Deferred";
        case TaxBucket::TaxFree:     return "Tax-Free (Roth/HSA)";
        default:                     return "Taxable";
    }
}

AssetClass classify_asset_class(
    const std::string& symbol,
    const std::string& commodity_name,
    const std::string& account_name)
{
    const std::string sym = to_upper(symbol);
    const std::string text = to_lower(symbol + " " + commodity_name + " " + account_name);

    // Explicit well-known ticker table
    static const std::unordered_map<std::string, AssetClass> kTickerMap = {
        // US Equity
        {"VTI", AssetClass::UsEquity}, {"VOO", AssetClass::UsEquity}, {"SPY", AssetClass::UsEquity},
        {"IVV", AssetClass::UsEquity}, {"VTSAX", AssetClass::UsEquity}, {"VFIAX", AssetClass::UsEquity},
        {"FXAIX", AssetClass::UsEquity}, {"FSKAX", AssetClass::UsEquity}, {"SWTSX", AssetClass::UsEquity},
        {"QQQ", AssetClass::UsEquity}, {"QQQM", AssetClass::UsEquity}, {"SCHD", AssetClass::UsEquity},
        {"SCHB", AssetClass::UsEquity}, {"ITOT", AssetClass::UsEquity}, {"VTV", AssetClass::UsEquity},
        {"VUG", AssetClass::UsEquity}, {"VO", AssetClass::UsEquity}, {"VB", AssetClass::UsEquity},
        {"IWM", AssetClass::UsEquity}, {"DIA", AssetClass::UsEquity}, {"RSP", AssetClass::UsEquity},
        {"FXAIX", AssetClass::UsEquity}, {"FZROX", AssetClass::UsEquity}, {"VIG", AssetClass::UsEquity},
        // International Equity
        {"VXUS", AssetClass::IntlEquity}, {"VTIAX", AssetClass::IntlEquity}, {"IXUS", AssetClass::IntlEquity},
        {"VEA", AssetClass::IntlEquity}, {"VWO", AssetClass::IntlEquity}, {"EFA", AssetClass::IntlEquity},
        {"EEM", AssetClass::IntlEquity}, {"FTIHX", AssetClass::IntlEquity}, {"FSPSX", AssetClass::IntlEquity},
        {"SCHF", AssetClass::IntlEquity}, {"SCHE", AssetClass::IntlEquity}, {"IEFA", AssetClass::IntlEquity},
        {"IEMG", AssetClass::IntlEquity}, {"FZILX", AssetClass::IntlEquity},
        // Fixed Income / Bonds
        {"BND", AssetClass::FixedIncome}, {"VBTLX", AssetClass::FixedIncome}, {"AGG", AssetClass::FixedIncome},
        {"FXNAX", AssetClass::FixedIncome}, {"SCHZ", AssetClass::FixedIncome}, {"SGOV", AssetClass::FixedIncome},
        {"BIL", AssetClass::FixedIncome}, {"SHY", AssetClass::FixedIncome}, {"IEF", AssetClass::FixedIncome},
        {"TLT", AssetClass::FixedIncome}, {"VGIT", AssetClass::FixedIncome}, {"VGLT", AssetClass::FixedIncome},
        {"VCIT", AssetClass::FixedIncome}, {"VCSH", AssetClass::FixedIncome}, {"TIP", AssetClass::FixedIncome},
        {"VTIP", AssetClass::FixedIncome}, {"MUB", AssetClass::FixedIncome}, {"VTEB", AssetClass::FixedIncome},
        {"BNDX", AssetClass::FixedIncome},
        // Real Estate / REIT
        {"VNQ", AssetClass::RealEstate}, {"VGSLX", AssetClass::RealEstate}, {"SCHH", AssetClass::RealEstate},
        {"IYR", AssetClass::RealEstate}, {"XLRE", AssetClass::RealEstate}, {"O", AssetClass::RealEstate},
        {"VNQI", AssetClass::RealEstate},
        // Cash & Money Market
        {"SPAXX", AssetClass::CashAndEquiv}, {"FDRXX", AssetClass::CashAndEquiv}, {"VMFXX", AssetClass::CashAndEquiv},
        {"VMMXX", AssetClass::CashAndEquiv}, {"SWVXX", AssetClass::CashAndEquiv}, {"SPRXX", AssetClass::CashAndEquiv},
        {"FZFXX", AssetClass::CashAndEquiv}, {"USD", AssetClass::CashAndEquiv},
        // Alternatives / Crypto / Gold
        {"GLD", AssetClass::Alternatives}, {"IAU", AssetClass::Alternatives}, {"SLV", AssetClass::Alternatives},
        {"IBIT", AssetClass::Alternatives}, {"FBTC", AssetClass::Alternatives}, {"GBTC", AssetClass::Alternatives},
        {"BTC", AssetClass::Alternatives}, {"ETH", AssetClass::Alternatives}
    };

    auto it = kTickerMap.find(sym);
    if (it != kTickerMap.end())
        return it->second;

    if (contains_any(text, {"money market", "cash", "sweep", "treasury bill", "settlement", "checking", "savings"}))
        return AssetClass::CashAndEquiv;
    if (contains_any(text, {"reit", "real estate", "property"}))
        return AssetClass::RealEstate;
    if (contains_any(text, {"bond", "treasury", "fixed income", "municipal", "muni", "tips", "income fund", "cd "}))
        return AssetClass::FixedIncome;
    if (contains_any(text, {"international", "intl", "emerging", "global ex", "foreign", "developed markets", "europe", "pacific"}))
        return AssetClass::IntlEquity;
    if (contains_any(text, {"bitcoin", "crypto", "gold", "silver", "commodity", "commodities"}))
        return AssetClass::Alternatives;
    if (contains_any(text, {"s&p", "500", "total stock", "total market", "equity", "growth", "value", "dividend", "nasdaq", "russell", "small cap", "mid cap", "large cap", "stock"}))
        return AssetClass::UsEquity;

    // If it's a stock/mutual account with a short ticker and no other hint, default to US Equity
    if (!sym.empty() && sym.size() <= 5)
        return AssetClass::UsEquity;

    return AssetClass::Other;
}

TaxBucket classify_tax_bucket(const std::string& account_name)
{
    const std::string low = to_lower(account_name);
    if (contains_any(low, {"roth", "hsa", "tax-free", "tax free", "tfsa"}))
        return TaxBucket::TaxFree;
    if (contains_any(low, {"401k", "401(k)", "403b", "403(b)", "457", "ira", "tsp", "sep", "simple", "rollover", "deferred", "pension"}))
        return TaxBucket::TaxDeferred;
    return TaxBucket::Taxable;
}

double default_expense_ratio_bps(
    const std::string& symbol,
    const std::string& commodity_name)
{
    const std::string sym = to_upper(symbol);
    static const std::unordered_map<std::string, double> kErBps = {
        {"FZROX", 0.0}, {"FZILX", 0.0}, {"FNILX", 0.0}, {"FZIPX", 0.0},
        {"FXAIX", 1.5}, {"FSKAX", 1.5}, {"FXNAX", 2.5}, {"FTIHX", 6.0}, {"FSPSX", 3.5},
        {"VTI", 3.0}, {"VOO", 3.0}, {"VTSAX", 4.0}, {"VFIAX", 4.0}, {"VTV", 4.0}, {"VUG", 4.0},
        {"VO", 4.0}, {"VB", 5.0}, {"VIG", 6.0}, {"VXUS", 7.0}, {"VTIAX", 11.0}, {"VEA", 6.0}, {"VWO", 8.0},
        {"BND", 3.0}, {"VBTLX", 5.0}, {"BNDX", 7.0}, {"VTEB", 5.0}, {"VNQ", 12.0}, {"VGSLX", 12.0},
        {"IVV", 3.0}, {"ITOT", 3.0}, {"IXUS", 7.0}, {"AGG", 3.0}, {"SGOV", 9.0},
        {"SCHB", 3.0}, {"SCHD", 6.0}, {"SCHF", 6.0}, {"SCHZ", 3.0},
        {"SPY", 9.45}, {"QQQ", 20.0}, {"QQQM", 15.0}, {"IWM", 19.0}, {"DIA", 16.0},
        {"SPAXX", 42.0}, {"FDRXX", 34.0}, {"VMFXX", 11.0}, {"SWVXX", 34.0}
    };

    auto it = kErBps.find(sym);
    if (it != kErBps.end())
        return it->second;

    const std::string low = to_lower(commodity_name);
    if (low.find("money market") != std::string::npos)
        return 30.0;
    if (low.find("index") != std::string::npos)
        return 5.0;
    return 0.0;
}

std::vector<TaxLotInput> compute_fifo_lots_from_splits(
    const std::string& account_name,
    const std::string& symbol,
    TaxBucket tax_bucket,
    const std::vector<SplitLotInput>& splits,
    double latest_price)
{
    std::vector<SplitLotInput> sorted = splits;
    std::stable_sort(sorted.begin(), sorted.end(),
        [](const SplitLotInput& a, const SplitLotInput& b) {
            return a.post_epoch < b.post_epoch;
        });

    struct OpenLot
    {
        int64_t open_epoch = 0;
        double shares = 0.0;
        double cost_basis = 0.0;
    };
    std::deque<OpenLot> queue;

    for (const auto& sp : sorted)
    {
        if (sp.shares_delta > 1e-9)
        {
            queue.push_back({sp.post_epoch, sp.shares_delta, std::max(0.0, sp.value_delta)});
        }
        else if (sp.shares_delta < -1e-9)
        {
            double to_sell = -sp.shares_delta;
            while (to_sell > 1e-9 && !queue.empty())
            {
                auto& front = queue.front();
                if (front.shares <= to_sell + 1e-9)
                {
                    to_sell -= front.shares;
                    queue.pop_front();
                }
                else
                {
                    double frac = to_sell / front.shares;
                    front.cost_basis *= (1.0 - frac);
                    front.shares -= to_sell;
                    to_sell = 0.0;
                }
            }
        }
    }

    std::vector<TaxLotInput> out;
    out.reserve(queue.size());
    int idx = 1;
    for (const auto& q : queue)
    {
        if (q.shares <= 1e-9)
            continue;
        TaxLotInput lot;
        lot.account_name = account_name;
        lot.symbol = symbol;
        lot.lot_title = "FIFO #" + std::to_string(idx++);
        lot.tax_bucket = tax_bucket;
        lot.open_epoch = q.open_epoch;
        lot.shares = q.shares;
        lot.cost_basis = q.cost_basis;
        lot.market_value = (latest_price > 0.0) ? (q.shares * latest_price) : q.cost_basis;
        lot.is_closed = false;
        out.push_back(std::move(lot));
    }
    return out;
}

InvestmentDashboardSummary analyze_portfolio(
    const std::vector<HoldingInput>& holdings,
    const std::vector<TaxLotInput>& lots,
    const std::vector<LedgerFeeTxn>& fees_12m,
    const TargetAllocation& targets,
    int64_t as_of_epoch,
    double harvest_loss_threshold)
{
    InvestmentDashboardSummary summary;

    std::array<double, static_cast<size_t>(AssetClass::Count)> ac_totals{};
    std::array<double, static_cast<size_t>(TaxBucket::Count)> tb_totals{};

    // 1. Holdings & asset/bucket totals
    for (const auto& h : holdings)
    {
        if (std::abs(h.market_value) < 0.01 && std::abs(h.shares) < 1e-6)
            continue;

        HoldingSummary hs;
        hs.account_name = h.account_name;
        hs.symbol = h.symbol;
        hs.commodity_name = h.commodity_name;
        hs.asset_class = (h.asset_class_override >= 0 &&
                          h.asset_class_override < static_cast<int>(AssetClass::Count))
                             ? static_cast<AssetClass>(h.asset_class_override)
                             : classify_asset_class(h.symbol, h.commodity_name, h.account_name);
        hs.tax_bucket = (h.tax_bucket_override >= 0 &&
                         h.tax_bucket_override < static_cast<int>(TaxBucket::Count))
                            ? static_cast<TaxBucket>(h.tax_bucket_override)
                            : classify_tax_bucket(h.account_name);
        hs.shares = h.shares;
        hs.latest_price = h.latest_price;
        hs.market_value = h.market_value;
        hs.cost_basis = h.cost_basis;
        hs.unrealized_gain = h.market_value - h.cost_basis;
        hs.unrealized_gain_pct = (std::abs(h.cost_basis) > 0.01)
                                     ? (100.0 * hs.unrealized_gain / h.cost_basis)
                                     : 0.0;
        hs.annual_fee_bps = (h.annual_fee_bps >= 0.0)
                                ? h.annual_fee_bps
                                : default_expense_ratio_bps(h.symbol, h.commodity_name);
        hs.annual_fee_dollars = std::max(0.0, h.market_value) * (hs.annual_fee_bps / 10000.0);

        summary.total_market_value += hs.market_value;
        summary.total_cost_basis += hs.cost_basis;
        summary.total_estimated_er_dollars += hs.annual_fee_dollars;

        ac_totals[static_cast<size_t>(hs.asset_class)] += hs.market_value;
        tb_totals[static_cast<size_t>(hs.tax_bucket)] += hs.market_value;

        summary.holdings.push_back(std::move(hs));
    }

    summary.total_unrealized_gain = summary.total_market_value - summary.total_cost_basis;
    summary.total_unrealized_pct = (std::abs(summary.total_cost_basis) > 0.01)
                                       ? (100.0 * summary.total_unrealized_gain / summary.total_cost_basis)
                                       : 0.0;
    summary.taxable_value = tb_totals[static_cast<size_t>(TaxBucket::Taxable)];
    summary.tax_deferred_value = tb_totals[static_cast<size_t>(TaxBucket::TaxDeferred)];
    summary.tax_free_value = tb_totals[static_cast<size_t>(TaxBucket::TaxFree)];

    if (summary.total_market_value > 0.01)
    {
        summary.weighted_er_bps =
            (summary.total_estimated_er_dollars / summary.total_market_value) * 10000.0;
        for (auto& hs : summary.holdings)
            hs.weight_pct = 100.0 * hs.market_value / summary.total_market_value;
    }

    std::sort(summary.holdings.begin(), summary.holdings.end(),
        [](const HoldingSummary& a, const HoldingSummary& b) {
            return a.market_value > b.market_value;
        });

    // 2. Asset allocation & rebalance drift
    for (size_t i = 0; i < static_cast<size_t>(AssetClass::Count); ++i)
    {
        AllocationSlice sl;
        sl.label = asset_class_label(static_cast<AssetClass>(i));
        sl.market_value = ac_totals[i];
        sl.target_pct = targets.pcts[i];
        if (summary.total_market_value > 0.01)
        {
            sl.actual_pct = 100.0 * sl.market_value / summary.total_market_value;
            sl.drift_pct = sl.actual_pct - sl.target_pct;
            sl.rebalance_dollars =
                (sl.target_pct / 100.0) * summary.total_market_value - sl.market_value;
        }
        summary.asset_allocation.push_back(std::move(sl));
    }

    // 3. Tax-location bucket allocation
    for (size_t i = 0; i < static_cast<size_t>(TaxBucket::Count); ++i)
    {
        AllocationSlice sl;
        sl.label = tax_bucket_label(static_cast<TaxBucket>(i));
        sl.market_value = tb_totals[i];
        sl.actual_pct = (summary.total_market_value > 0.01)
                            ? (100.0 * sl.market_value / summary.total_market_value)
                            : 0.0;
        summary.bucket_allocation.push_back(std::move(sl));
    }

    // 4. Tax Lots & Tax-Loss Harvesting
    for (const auto& lot : lots)
    {
        if (lot.is_closed || std::abs(lot.shares) < 1e-6)
            continue;

        TaxLotRow row;
        row.account_name = lot.account_name;
        row.symbol = lot.symbol;
        row.lot_title = lot.lot_title;
        row.tax_bucket = lot.tax_bucket;
        row.open_epoch = lot.open_epoch;
        row.holding_days = (lot.open_epoch > 0 && as_of_epoch >= lot.open_epoch)
                               ? static_cast<int>((as_of_epoch - lot.open_epoch) / 86400)
                               : 0;
        row.is_long_term = (row.holding_days >= 365);
        row.days_until_lt = row.is_long_term ? 0 : (365 - row.holding_days);
        row.shares = lot.shares;
        row.cost_basis = lot.cost_basis;
        row.market_value = lot.market_value;
        row.unrealized_gain = lot.market_value - lot.cost_basis;
        row.unrealized_gain_pct = (std::abs(lot.cost_basis) > 0.01)
                                      ? (100.0 * row.unrealized_gain / lot.cost_basis)
                                      : 0.0;
        row.harvest_candidate = (row.tax_bucket == TaxBucket::Taxable &&
                                 row.unrealized_gain <= -std::abs(harvest_loss_threshold));

        if (row.is_long_term)
            summary.lt_unrealized_gain += row.unrealized_gain;
        else
            summary.st_unrealized_gain += row.unrealized_gain;

        if (row.harvest_candidate)
        {
            summary.harvestable_loss_total += -row.unrealized_gain;
            ++summary.harvest_candidate_count;
        }
        summary.tax_lots.push_back(std::move(row));
    }

    std::sort(summary.tax_lots.begin(), summary.tax_lots.end(),
        [](const TaxLotRow& a, const TaxLotRow& b) {
            if (a.harvest_candidate != b.harvest_candidate)
                return a.harvest_candidate > b.harvest_candidate;
            return a.unrealized_gain < b.unrealized_gain;
        });

    // 5. Fee Drag breakdown (explicit 12m ledger fees + estimated fund ERs)
    std::map<std::string, FeeBreakdownRow> fee_map;
    for (const auto& hs : summary.holdings)
    {
        std::string key = hs.symbol.empty() ? hs.account_name : hs.symbol;
        auto& row = fee_map[key];
        row.source = key;
        if (row.account_name.empty())
            row.account_name = hs.account_name;
        else if (row.account_name.find(hs.account_name) == std::string::npos)
            row.account_name = "Multiple";
        row.market_value += hs.market_value;
        row.er_bps = hs.annual_fee_bps;
        row.estimated_er_dollars += hs.annual_fee_dollars;
    }

    for (const auto& f : fees_12m)
    {
        if (f.amount <= 0.0)
            continue;
        summary.explicit_fees_12m += f.amount;
        std::string key = f.payee.empty() ? f.account_name : ("Fee: " + f.payee);
        auto& row = fee_map[key];
        row.source = key;
        row.account_name = f.account_name;
        row.explicit_fees_12m += f.amount;
    }

    for (auto& kv : fee_map)
    {
        kv.second.total_annual_drag =
            kv.second.estimated_er_dollars + kv.second.explicit_fees_12m;
        if (kv.second.total_annual_drag > 0.01 || kv.second.market_value > 0.01)
            summary.fee_rows.push_back(std::move(kv.second));
    }

    std::sort(summary.fee_rows.begin(), summary.fee_rows.end(),
        [](const FeeBreakdownRow& a, const FeeBreakdownRow& b) {
            return a.total_annual_drag > b.total_annual_drag;
        });

    summary.total_annual_fee_drag =
        summary.total_estimated_er_dollars + summary.explicit_fees_12m;

    return summary;
}

} // namespace gnc::investment
