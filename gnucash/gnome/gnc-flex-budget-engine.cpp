/********************************************************************
 * gnc-flex-budget-engine.cpp -- Pure C++17 analytics engine for    *
 * Flex, Fixed, and Rollover (Sinking Fund) Budgeting.              *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#include "gnc-flex-budget-engine.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <map>
#include <unordered_map>

namespace gnc::budget {

namespace {

std::string to_lower(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool contains_any(const std::string& hay, const std::vector<const char*>& needles)
{
    for (const char* n : needles)
    {
        if (hay.find(n) != std::string::npos)
            return true;
    }
    return false;
}

int ym_index(int year, int month) noexcept
{
    return year * 12 + (month - 1);
}

void epoch_to_ym_d(int64_t epoch, int& out_y, int& out_m, int& out_d) noexcept
{
    std::time_t t = static_cast<std::time_t>(epoch);
    std::tm tm_utc{};
    gmtime_r(&t, &tm_utc);
    out_y = tm_utc.tm_year + 1900;
    out_m = tm_utc.tm_mon + 1;
    out_d = tm_utc.tm_mday;
}

std::string leaf_name(const std::string& full_name)
{
    auto pos = full_name.rfind(':');
    if (pos == std::string::npos)
        return full_name;
    return full_name.substr(pos + 1);
}

} // namespace

const char* bucket_type_label(BudgetBucketType bt) noexcept
{
    switch (bt)
    {
        case BudgetBucketType::Fixed:    return "Fixed";
        case BudgetBucketType::Flexible: return "Flexible";
        case BudgetBucketType::Rollover: return "Rollover";
        default:                         return "Flexible";
    }
}

int days_in_month(int year, int month) noexcept
{
    static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12)
        return 30;
    int d = kDays[month - 1];
    if (month == 2)
    {
        const bool leap = ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0));
        if (leap) d = 29;
    }
    return d;
}

BudgetBucketType suggest_bucket_type(const std::string& account_name)
{
    const std::string low = to_lower(account_name);
    if (contains_any(low, {"mortgage", "rent", "hoa", "utility", "utilities", "electric",
                           "water", "internet", "phone", "insurance", "property tax",
                           "childcare", "tuition", "subscription", "loan", "car payment"}))
        return BudgetBucketType::Fixed;

    if (contains_any(low, {"travel", "vacation", "auto maintenance", "car repair", "home repair",
                           "maintenance", "medical", "dental", "gifts", "holiday", "charity",
                           "annual", "clothing", "furniture", "vet", "pet"}))
        return BudgetBucketType::Rollover;

    return BudgetBucketType::Flexible;
}

int match_category_rule(
    const std::string& account_name,
    const std::vector<BudgetCategoryRule>& rules)
{
    const std::string low_acct = to_lower(account_name);
    int best_idx = -1;
    size_t best_len = 0;

    for (size_t i = 0; i < rules.size(); ++i)
    {
        const std::string pat = to_lower(rules[i].account_pattern);
        if (pat.empty())
            continue;
        if (low_acct.find(pat) != std::string::npos)
        {
            if (pat.size() > best_len)
            {
                best_len = pat.size();
                best_idx = static_cast<int>(i);
            }
        }
    }
    return best_idx;
}

std::vector<BudgetCategoryRule> seed_rules_from_history(
    const std::vector<BudgetLedgerTxn>& txns,
    int target_year,
    int target_month,
    int lookback_months)
{
    if (lookback_months < 1)
        lookback_months = 1;
    const int target_ym = ym_index(target_year, target_month);
    const int start_ym = target_ym - lookback_months; // exclude target_ym or include prior N months

    std::map<std::string, double> totals;
    for (const auto& t : txns)
    {
        if (t.is_income || t.account_name.empty())
            continue;
        int y = 0, m = 0, d = 0;
        epoch_to_ym_d(t.post_epoch, y, m, d);
        int ym = ym_index(y, m);
        if (ym >= start_ym && ym < target_ym)
            totals[t.account_name] += t.amount;
    }

    // Fallback: include target_ym if prior months had no data
    if (totals.empty())
    {
        for (const auto& t : txns)
        {
            if (t.is_income || t.account_name.empty())
                continue;
            int y = 0, m = 0, d = 0;
            epoch_to_ym_d(t.post_epoch, y, m, d);
            if (ym_index(y, m) == target_ym)
                totals[t.account_name] += t.amount;
        }
        lookback_months = 1;
    }

    std::vector<std::pair<std::string, double>> sorted;
    for (const auto& kv : totals)
    {
        double avg = kv.second / static_cast<double>(lookback_months);
        if (avg >= 5.0)
            sorted.emplace_back(kv.first, std::round(avg));
    }
    std::sort(sorted.begin(), sorted.end(),
        [](const auto& a, const auto& b) { return a.second > b.second; });

    if (sorted.size() > 25)
        sorted.resize(25);

    std::vector<BudgetCategoryRule> out;
    int idx = 1;
    for (const auto& item : sorted)
    {
        BudgetCategoryRule r;
        r.id = "rule_" + std::to_string(idx++);
        r.account_pattern = item.first;
        r.display_name = leaf_name(item.first);
        r.bucket_type = suggest_bucket_type(item.first);
        r.monthly_budget = item.second;
        out.push_back(std::move(r));
    }
    return out;
}

FlexBudgetSummary compute_flex_budget(
    const std::vector<BudgetCategoryRule>& rules,
    const std::vector<BudgetLedgerTxn>& txns,
    int target_year,
    int target_month,
    int64_t as_of_epoch,
    int rollover_lookback_months)
{
    FlexBudgetSummary res;
    res.year = target_year;
    res.month = target_month;
    res.days_in_month = days_in_month(target_year, target_month);

    int as_y = 0, as_m = 0, as_d = 0;
    epoch_to_ym_d(as_of_epoch, as_y, as_m, as_d);
    const int target_ym = ym_index(target_year, target_month);
    const int as_ym = ym_index(as_y, as_m);

    if (as_ym == target_ym)
    {
        res.day_of_month = std::clamp(as_d, 1, res.days_in_month);
        res.days_remaining = std::max(1, res.days_in_month - res.day_of_month + 1);
    }
    else if (as_ym > target_ym)
    {
        res.day_of_month = res.days_in_month;
        res.days_remaining = 1;
    }
    else
    {
        res.day_of_month = 1;
        res.days_remaining = res.days_in_month;
    }

    if (rollover_lookback_months < 0)
        rollover_lookback_months = 0;
    if (rollover_lookback_months > 24)
        rollover_lookback_months = 24;
    const int start_ym = target_ym - rollover_lookback_months;

    // Accumulate spend per (rule_idx, ym_offset)
    const size_t n_rules = rules.size();
    const int n_months = rollover_lookback_months + 1;
    std::vector<std::vector<double>> rule_spend(n_rules, std::vector<double>(static_cast<size_t>(n_months), 0.0));
    std::map<std::string, double> unbudgeted_map;

    for (const auto& t : txns)
    {
        int y = 0, m = 0, d = 0;
        epoch_to_ym_d(t.post_epoch, y, m, d);
        int ym = ym_index(y, m);

        if (t.is_income)
        {
            if (ym == target_ym)
                res.monthly_income += t.amount;
            continue;
        }

        if (ym < start_ym || ym > target_ym)
            continue;

        int ridx = match_category_rule(t.account_name, rules);
        if (ridx >= 0)
        {
            rule_spend[static_cast<size_t>(ridx)][static_cast<size_t>(ym - start_ym)] += t.amount;
        }
        else if (ym == target_ym)
        {
            unbudgeted_map[t.account_name] += t.amount;
            res.unbudgeted_spent += t.amount;
        }
    }

    // Roll forward each rule from start_ym to target_ym
    for (size_t i = 0; i < n_rules; ++i)
    {
        const auto& r = rules[i];
        double rollover_bal = r.initial_rollover;
        double last_rollover_in = 0.0;
        double last_available = r.monthly_budget;
        double last_spent = 0.0;
        double last_remaining = 0.0;
        double last_rollover_out = 0.0;

        for (int mi = 0; mi < n_months; ++mi)
        {
            const double spent = rule_spend[i][static_cast<size_t>(mi)];
            if (r.bucket_type == BudgetBucketType::Rollover)
            {
                last_rollover_in = rollover_bal;
                last_available = r.monthly_budget + last_rollover_in;
                last_spent = spent;
                last_remaining = last_available - last_spent;
                last_rollover_out = last_remaining;
                if (r.rollover_cap > 0.0 && last_rollover_out > r.rollover_cap)
                    last_rollover_out = r.rollover_cap;
                rollover_bal = last_rollover_out;
            }
            else
            {
                last_rollover_in = 0.0;
                last_available = r.monthly_budget;
                last_spent = spent;
                last_remaining = last_available - last_spent;
                last_rollover_out = 0.0;
            }
        }

        CategoryMonthStatus st;
        st.rule = r;
        st.rollover_in = last_rollover_in;
        st.monthly_budget = r.monthly_budget;
        st.available = last_available;
        st.spent = last_spent;
        st.remaining = last_remaining;
        st.rollover_out = last_rollover_out;
        st.pct_used = (last_available > 0.01) ? (100.0 * last_spent / last_available) : 0.0;
        st.over_budget = (last_remaining < -0.01);

        switch (r.bucket_type)
        {
            case BudgetBucketType::Fixed:
                res.fixed_budgeted += st.monthly_budget;
                res.fixed_spent += st.spent;
                res.fixed_remaining += st.remaining;
                break;
            case BudgetBucketType::Flexible:
                res.flex_budgeted += st.monthly_budget;
                res.flex_spent += st.spent;
                res.flex_remaining += st.remaining;
                break;
            case BudgetBucketType::Rollover:
                res.rollover_budgeted += st.monthly_budget;
                res.rollover_available += st.available;
                res.rollover_spent += st.spent;
                res.rollover_balance_end += st.rollover_out;
                break;
        }
        res.categories.push_back(std::move(st));
    }

    res.flex_daily_allowance = res.flex_remaining / static_cast<double>(res.days_remaining);
    res.total_budgeted = res.fixed_budgeted + res.flex_budgeted + res.rollover_budgeted;
    res.total_spent = res.fixed_spent + res.flex_spent + res.rollover_spent + res.unbudgeted_spent;
    res.net_cashflow_left = res.monthly_income - res.total_spent;

    for (const auto& kv : unbudgeted_map)
        res.unbudgeted_categories.emplace_back(kv.first, kv.second);
    std::sort(res.unbudgeted_categories.begin(), res.unbudgeted_categories.end(),
        [](const auto& a, const auto& b) { return a.second > b.second; });

    return res;
}

std::string serialize_rules_json(const std::vector<BudgetCategoryRule>& rules)
{
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& r : rules)
    {
        arr.push_back({
            {"id", r.id},
            {"account_pattern", r.account_pattern},
            {"display_name", r.display_name},
            {"bucket_type", static_cast<int>(r.bucket_type)},
            {"monthly_budget", r.monthly_budget},
            {"initial_rollover", r.initial_rollover},
            {"rollover_cap", r.rollover_cap}
        });
    }
    return arr.dump(2);
}

std::vector<BudgetCategoryRule> deserialize_rules_json(const std::string& json_text)
{
    std::vector<BudgetCategoryRule> out;
    if (json_text.empty())
        return out;
    try
    {
        auto arr = nlohmann::json::parse(json_text);
        if (!arr.is_array())
            return out;
        for (const auto& item : arr)
        {
            BudgetCategoryRule r;
            r.id = item.value("id", "");
            r.account_pattern = item.value("account_pattern", "");
            r.display_name = item.value("display_name", "");
            int bt = item.value("bucket_type", 1);
            if (bt < 0 || bt > 2) bt = 1;
            r.bucket_type = static_cast<BudgetBucketType>(bt);
            r.monthly_budget = item.value("monthly_budget", 0.0);
            r.initial_rollover = item.value("initial_rollover", 0.0);
            r.rollover_cap = item.value("rollover_cap", 0.0);
            if (!r.account_pattern.empty())
                out.push_back(std::move(r));
        }
    }
    catch (...)
    {
        return {};
    }
    return out;
}

} // namespace gnc::budget
