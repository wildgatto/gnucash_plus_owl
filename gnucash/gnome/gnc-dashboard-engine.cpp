/********************************************************************
 * gnc-dashboard-engine.cpp -- Pure C++17 analytics engine for the  *
 * GnuCash + Owl Unified Home Dashboard, Cashflow Sankey, and       *
 * Subscription / Recurring Bill Radar & Safe-to-Spend Calendar.    *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#include "gnc-dashboard-engine.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numeric>
#include <unordered_map>
#include <utility>

namespace gnc::dashboard {

namespace {

constexpr int64_t kSecPerDay = 86400;

int64_t days_from_civil(int y, unsigned m, unsigned d) noexcept
{
    y -= (m <= 2);
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

void civil_from_days(int64_t z, int& y, int& m, int& d) noexcept
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    m = static_cast<int>(mp + (mp < 10 ? 3 : -9));
    y += (m <= 2);
}

void step_month_back(int& y, int& m) noexcept
{
    --m;
    if (m < 1)
    {
        m = 12;
        --y;
    }
}

bool classify_cadence(double median_days, BillCadence& out_cad, int& out_days, double& out_annual_mult) noexcept
{
    if (median_days >= 5.5 && median_days <= 8.5)
    {
        out_cad = BillCadence::Weekly;
        out_days = 7;
        out_annual_mult = 52.0;
        return true;
    }
    if (median_days >= 12.0 && median_days <= 16.0)
    {
        out_cad = BillCadence::BiWeekly;
        out_days = 14;
        out_annual_mult = 26.0;
        return true;
    }
    if (median_days >= 25.0 && median_days <= 35.0)
    {
        out_cad = BillCadence::Monthly;
        out_days = 30;
        out_annual_mult = 12.0;
        return true;
    }
    if (median_days >= 80.0 && median_days <= 102.0)
    {
        out_cad = BillCadence::Quarterly;
        out_days = 91;
        out_annual_mult = 4.0;
        return true;
    }
    if (median_days >= 345.0 && median_days <= 385.0)
    {
        out_cad = BillCadence::Annual;
        out_days = 365;
        out_annual_mult = 1.0;
        return true;
    }
    return false;
}

} // namespace

void epoch_to_ymd(int64_t epoch, int& out_year, int& out_month, int& out_day) noexcept
{
    int64_t days = epoch >= 0 ? (epoch / kSecPerDay) : ((epoch - kSecPerDay + 1) / kSecPerDay);
    civil_from_days(days, out_year, out_month, out_day);
}

int64_t ymd_to_epoch(int year, int month, int day) noexcept
{
    return days_from_civil(year, static_cast<unsigned>(std::clamp(month, 1, 12)),
                           static_cast<unsigned>(std::clamp(day, 1, 31))) * kSecPerDay + 43200;
}

const char* cadence_label(BillCadence c) noexcept
{
    switch (c)
    {
    case BillCadence::Weekly:    return "Weekly";
    case BillCadence::BiWeekly:  return "Bi-Weekly";
    case BillCadence::Monthly:   return "Monthly";
    case BillCadence::Quarterly: return "Quarterly";
    case BillCadence::Annual:    return "Annual";
    }
    return "Monthly";
}

std::string normalize_payee_name(const std::string& raw)
{
    std::string s;
    s.reserve(raw.size());
    for (unsigned char c : raw)
    {
        if (std::isalnum(c))
            s.push_back(static_cast<char>(std::tolower(c)));
        else
            s.push_back(' ');
    }

    // Strip common bank prefixes and pure numeric/store-id tokens
    std::vector<std::string> tokens;
    size_t i = 0;
    while (i < s.size())
    {
        while (i < s.size() && s[i] == ' ') ++i;
        size_t j = i;
        while (j < s.size() && s[j] != ' ') ++j;
        if (j > i)
        {
            std::string tok = s.substr(i, j - i);
            bool all_digits = std::all_of(tok.begin(), tok.end(),
                [](unsigned char ch) { return std::isdigit(ch) != 0; });
            if (!all_digits &&
                tok != "pos" && tok != "debit" && tok != "dc" &&
                tok != "ach" && tok != "autopay" && tok != "payment" &&
                tok != "purchase" && tok != "recurring" && tok != "chk" &&
                tok != "card" && tok != "com" && tok != "www" && tok.size() > 1)
            {
                tokens.push_back(std::move(tok));
            }
        }
        i = j;
    }

    if (tokens.empty())
    {
        // Fallback: trimmed lowercase alphanumeric
        std::string fb;
        for (unsigned char c : raw)
            if (std::isalnum(c)) fb.push_back(static_cast<char>(std::tolower(c)));
        return fb;
    }

    // Keep up to first 3 meaningful tokens to collapse location suffixes ("ORLANDO FL")
    std::string out;
    const size_t keep = std::min<size_t>(tokens.size(), 3);
    for (size_t k = 0; k < keep; ++k)
    {
        if (k > 0) out.push_back(' ');
        out += tokens[k];
    }
    return out;
}

std::vector<CategoryVarianceRow> compute_category_variance(
    const std::vector<LedgerTxn>& txns,
    int cur_year,
    int cur_month)
{
    int m1_y = cur_year, m1_m = cur_month;
    step_month_back(m1_y, m1_m);
    int m2_y = m1_y, m2_m = m1_m;
    step_month_back(m2_y, m2_m);
    int m3_y = m2_y, m3_m = m2_m;
    step_month_back(m3_y, m3_m);

    struct Accum { double cur = 0.0; double prev = 0.0; double sum3 = 0.0; };
    std::unordered_map<std::string, Accum> by_cat;

    for (const auto& t : txns)
    {
        if (t.is_income || t.amount <= 0.0)
            continue;
        int y = 0, m = 0, d = 0;
        epoch_to_ymd(t.post_epoch, y, m, d);
        const std::string& cat = t.category.empty() ? std::string("Uncategorized") : t.category;
        if (y == cur_year && m == cur_month)
            by_cat[cat].cur += t.amount;
        else if (y == m1_y && m == m1_m)
        {
            by_cat[cat].prev += t.amount;
            by_cat[cat].sum3 += t.amount;
        }
        else if ((y == m2_y && m == m2_m) || (y == m3_y && m == m3_m))
        {
            by_cat[cat].sum3 += t.amount;
        }
    }

    std::vector<CategoryVarianceRow> rows;
    rows.reserve(by_cat.size());
    for (const auto& [cat, acc] : by_cat)
    {
        if (acc.cur < 0.01 && acc.prev < 0.01 && acc.sum3 < 0.01)
            continue;
        CategoryVarianceRow r;
        r.category = cat;
        r.current_month = acc.cur;
        r.prev_month = acc.prev;
        r.avg_3m = acc.sum3 / 3.0;
        r.delta_vs_prev = acc.cur - acc.prev;
        r.pct_change = (acc.prev > 1e-6) ? ((r.delta_vs_prev / acc.prev) * 100.0) : 0.0;
        rows.push_back(std::move(r));
    }

    std::sort(rows.begin(), rows.end(), [](const CategoryVarianceRow& a, const CategoryVarianceRow& b) {
        return a.current_month > b.current_month;
    });
    return rows;
}

SankeySummary compute_cashflow_sankey(
    const std::vector<LedgerTxn>& txns,
    int64_t start_epoch,
    int64_t end_epoch,
    size_t max_expense_nodes)
{
    SankeySummary s;
    std::unordered_map<std::string, double> exp_by_cat;

    for (const auto& t : txns)
    {
        if (t.post_epoch < start_epoch || t.post_epoch > end_epoch || t.amount <= 0.0)
            continue;
        if (t.is_income)
        {
            s.total_income += t.amount;
        }
        else if (t.is_tax)
        {
            s.total_taxes += t.amount;
        }
        else
        {
            s.total_expenses += t.amount;
            const std::string& cat = t.category.empty() ? std::string("Other Expenses") : t.category;
            exp_by_cat[cat] += t.amount;
        }
    }

    s.net_savings = s.total_income - s.total_taxes - s.total_expenses;
    s.savings_rate_pct = (s.total_income > 1e-6) ? ((s.net_savings / s.total_income) * 100.0) : 0.0;

    if (s.total_taxes > 0.01)
        s.right_nodes.push_back({"Taxes", s.total_taxes, 1});

    std::vector<std::pair<std::string, double>> sorted_exp(exp_by_cat.begin(), exp_by_cat.end());
    std::sort(sorted_exp.begin(), sorted_exp.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });

    double other_sum = 0.0;
    for (size_t i = 0; i < sorted_exp.size(); ++i)
    {
        if (i < max_expense_nodes)
            s.right_nodes.push_back({sorted_exp[i].first, sorted_exp[i].second, 2});
        else
            other_sum += sorted_exp[i].second;
    }
    if (other_sum > 0.01)
        s.right_nodes.push_back({"Other Expenses", other_sum, 2});

    if (s.net_savings > 0.01)
        s.right_nodes.push_back({"Net Savings", s.net_savings, 3});
    else if (s.net_savings < -0.01)
        s.right_nodes.push_back({"Cashflow Deficit", -s.net_savings, 4});

    return s;
}

std::vector<RecurringBill> detect_recurring_bills(
    const std::vector<LedgerTxn>& txns,
    int64_t as_of_epoch,
    double hike_threshold_pct)
{
    std::unordered_map<std::string, std::vector<const LedgerTxn*>> grouped;
    for (const auto& t : txns)
    {
        if (t.is_income || t.amount <= 0.50)
            continue;
        std::string key = normalize_payee_name(t.payee);
        if (key.size() < 2)
            continue;
        grouped[key].push_back(&t);
    }

    std::vector<RecurringBill> out;
    for (auto& [key, list] : grouped)
    {
        if (list.size() < 2)
            continue;
        std::sort(list.begin(), list.end(),
                  [](const LedgerTxn* a, const LedgerTxn* b) { return a->post_epoch < b->post_epoch; });

        // Collapse same-day duplicate splits for the same payee
        std::vector<const LedgerTxn*> dedup;
        for (const LedgerTxn* t : list)
        {
            if (!dedup.empty() && std::abs(t->post_epoch - dedup.back()->post_epoch) < 2 * kSecPerDay)
                continue;
            dedup.push_back(t);
        }
        if (dedup.size() < 2)
            continue;

        std::vector<double> gaps;
        gaps.reserve(dedup.size() - 1);
        for (size_t i = 1; i < dedup.size(); ++i)
            gaps.push_back(static_cast<double>(dedup[i]->post_epoch - dedup[i - 1]->post_epoch) / static_cast<double>(kSecPerDay));

        std::vector<double> sorted_gaps = gaps;
        std::sort(sorted_gaps.begin(), sorted_gaps.end());
        double median_gap = sorted_gaps[sorted_gaps.size() / 2];

        BillCadence cad = BillCadence::Monthly;
        int cad_days = 30;
        double annual_mult = 12.0;
        if (!classify_cadence(median_gap, cad, cad_days, annual_mult))
            continue;

        // Require >= 3 occurrences for sub-annual cadences to suppress noise
        if (cad != BillCadence::Annual && dedup.size() < 3)
            continue;

        // Verify cadence regularity: >= 65% of intervals within tolerance of cadence_days
        const double tol = std::max(4.0, cad_days * 0.22);
        size_t regular_cnt = 0;
        for (double g : gaps)
            if (std::abs(g - cad_days) <= tol)
                ++regular_cnt;
        if (static_cast<double>(regular_cnt) / static_cast<double>(gaps.size()) < 0.65)
            continue;

        // Verify amount stability (reject wild random store visits where CV > 0.55)
        double sum_amt = 0.0;
        for (const LedgerTxn* t : dedup)
            sum_amt += t->amount;
        double mean_amt = sum_amt / static_cast<double>(dedup.size());
        double var_sum = 0.0;
        for (const LedgerTxn* t : dedup)
        {
            double diff = t->amount - mean_amt;
            var_sum += diff * diff;
        }
        double std_dev = std::sqrt(var_sum / static_cast<double>(dedup.size()));
        if (mean_amt > 1e-6 && (std_dev / mean_amt) > 0.55)
            continue;

        // Ignore stale subscriptions that stopped > 2.2x cadence ago
        const int64_t last_ep = dedup.back()->post_epoch;
        const double days_since_last = static_cast<double>(as_of_epoch - last_ep) / static_cast<double>(kSecPerDay);
        if (days_since_last > std::max(75.0, cad_days * 2.2))
            continue;

        RecurringBill rb;
        rb.payee = dedup.back()->payee;
        rb.normalized_key = key;
        rb.category = dedup.back()->category;
        rb.cadence = cad;
        rb.cadence_days = cad_days;
        rb.latest_amount = dedup.back()->amount;
        rb.prev_amount = dedup[dedup.size() - 2]->amount;
        rb.avg_amount = mean_amt;
        rb.occurrences = static_cast<int>(dedup.size());
        rb.last_epoch = last_ep;
        rb.annualized_cost = rb.latest_amount * annual_mult;

        if (rb.prev_amount > 1e-6)
        {
            rb.hike_pct = ((rb.latest_amount - rb.prev_amount) / rb.prev_amount) * 100.0;
            rb.price_hiked = (rb.hike_pct >= hike_threshold_pct) && ((rb.latest_amount - rb.prev_amount) >= 1.0);
        }

        int64_t next_ep = last_ep + static_cast<int64_t>(cad_days) * kSecPerDay;
        while (next_ep < as_of_epoch)
            next_ep += static_cast<int64_t>(cad_days) * kSecPerDay;
        rb.next_due_epoch = next_ep;

        out.push_back(std::move(rb));
    }

    std::sort(out.begin(), out.end(), [](const RecurringBill& a, const RecurringBill& b) {
        if (a.price_hiked != b.price_hiked)
            return a.price_hiked > b.price_hiked;
        return a.annualized_cost > b.annualized_cost;
    });
    return out;
}

SafeToSpendProjection project_safe_to_spend(
    double starting_checking,
    const std::vector<RecurringBill>& bills,
    int64_t as_of_epoch,
    int horizon_days)
{
    horizon_days = std::clamp(horizon_days, 1, 365);
    SafeToSpendProjection proj;
    proj.starting_checking = starting_checking;

    const int64_t end_epoch = as_of_epoch + static_cast<int64_t>(horizon_days) * kSecPerDay;
    for (const auto& b : bills)
    {
        if (b.cadence_days <= 0 || b.latest_amount <= 0.0)
            continue;
        int64_t due = b.next_due_epoch;
        while (due < as_of_epoch)
            due += static_cast<int64_t>(b.cadence_days) * kSecPerDay;
        while (due <= end_epoch)
        {
            int d_off = static_cast<int>((due - as_of_epoch) / kSecPerDay);
            if (d_off <= 30) proj.bills_30d += b.latest_amount;
            if (d_off <= 60) proj.bills_60d += b.latest_amount;
            if (d_off <= 90) proj.bills_90d += b.latest_amount;

            UpcomingBillEvent ev;
            ev.due_epoch = due;
            ev.days_from_now = d_off;
            ev.payee = b.payee;
            ev.category = b.category;
            ev.amount = b.latest_amount;
            proj.upcoming_events.push_back(std::move(ev));

            due += static_cast<int64_t>(b.cadence_days) * kSecPerDay;
        }
    }

    std::sort(proj.upcoming_events.begin(), proj.upcoming_events.end(),
              [](const UpcomingBillEvent& a, const UpcomingBillEvent& b) {
                  if (a.due_epoch != b.due_epoch)
                      return a.due_epoch < b.due_epoch;
                  return a.amount > b.amount;
              });

    proj.daily_balances.assign(static_cast<size_t>(horizon_days + 1), starting_checking);
    std::vector<double> daily_outflow(static_cast<size_t>(horizon_days + 1), 0.0);

    double running = starting_checking;
    for (auto& ev : proj.upcoming_events)
    {
        running -= ev.amount;
        ev.projected_checking_after = running;
        int idx = std::clamp(ev.days_from_now, 0, horizon_days);
        daily_outflow[static_cast<size_t>(idx)] += ev.amount;
    }

    double bal = starting_checking;
    proj.min_projected_balance = starting_checking;
    for (int d = 0; d <= horizon_days; ++d)
    {
        bal -= daily_outflow[static_cast<size_t>(d)];
        proj.daily_balances[static_cast<size_t>(d)] = bal;
        proj.min_projected_balance = std::min(proj.min_projected_balance, bal);
    }

    proj.safe_30d = starting_checking - proj.bills_30d;
    proj.safe_60d = starting_checking - proj.bills_60d;
    proj.safe_90d = starting_checking - proj.bills_90d;
    return proj;
}

} // namespace gnc::dashboard
