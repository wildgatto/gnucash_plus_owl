/********************************************************************
 * gnc-forecast-engine.cpp -- Pure C++17 analytics engine for       *
 * 1-to-10 Year Net Worth & Cashflow Forecasting ("What-If" Sandbox).*
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#include "gnc-forecast-engine.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gnc::forecast {

namespace {

struct SimState
{
    double cash = 0.0;
    double investments = 0.0;
    double debt = 0.0;

    double net_worth() const noexcept
    {
        return cash + investments - debt;
    }
};

void step_month(
    SimState& st,
    const ForecastBaseline& base,
    const std::vector<LifeEvent>& events,
    int month_offset,
    bool apply_events,
    double& out_cashflow)
{
    // Monthly compounding rates
    const double cash_r = (st.cash > 0.0) ? (base.annual_cash_yield_pct / 1200.0) : 0.0;
    const double inv_r = base.annual_invest_return_pct / 1200.0;
    const double debt_r = (st.debt > 0.0) ? (base.annual_debt_apr_pct / 1200.0) : 0.0;

    st.cash *= (1.0 + cash_r);
    st.investments *= (1.0 + inv_r);
    st.debt *= (1.0 + debt_r);

    // Inflation-adjusted baseline expenses
    const double infl_factor = std::pow(1.0 + base.annual_inflation_pct / 100.0,
                                        static_cast<double>(month_offset) / 12.0);
    double inc = base.monthly_income;
    double exp = base.monthly_expenses * infl_factor;

    if (apply_events)
    {
        for (const auto& ev : events)
        {
            if (!ev.enabled)
                continue;

            if (ev.type == LifeEventType::OneTimeExpense && month_offset == ev.start_month_offset)
            {
                if (ev.funding == FundingSource::Cash)
                    st.cash -= ev.amount;
                else if (ev.funding == FundingSource::Investments)
                    st.investments -= ev.amount;
                else if (ev.funding == FundingSource::NewDebt)
                    st.debt += ev.amount;
            }
            else if (ev.type == LifeEventType::OneTimeIncome && month_offset == ev.start_month_offset)
            {
                if (ev.funding == FundingSource::Investments)
                    st.investments += ev.amount;
                else
                    st.cash += ev.amount;
            }
            else if (ev.type == LifeEventType::RecurringExpenseDelta)
            {
                const bool active = (month_offset >= ev.start_month_offset) &&
                                    (ev.duration_months <= 0 ||
                                     month_offset < ev.start_month_offset + ev.duration_months);
                if (active)
                    exp += ev.amount;
            }
            else if (ev.type == LifeEventType::RecurringIncomeDelta)
            {
                const bool active = (month_offset >= ev.start_month_offset) &&
                                    (ev.duration_months <= 0 ||
                                     month_offset < ev.start_month_offset + ev.duration_months);
                if (active)
                    inc += ev.amount;
            }
        }
    }

    out_cashflow = inc - exp;
    st.cash += out_cashflow;

    // Optional excess cash sweep into investments
    if (base.cash_sweep_floor > 0.0 && st.cash > base.cash_sweep_floor)
    {
        double excess = st.cash - base.cash_sweep_floor;
        st.cash = base.cash_sweep_floor;
        st.investments += excess;
    }
}

} // namespace

const char* event_type_label(LifeEventType t) noexcept
{
    switch (t)
    {
        case LifeEventType::OneTimeExpense:        return "One-Time Expense";
        case LifeEventType::OneTimeIncome:         return "One-Time Income";
        case LifeEventType::RecurringExpenseDelta: return "Monthly Expense +/-";
        case LifeEventType::RecurringIncomeDelta:  return "Monthly Income +/-";
        default:                                   return "One-Time Expense";
    }
}

const char* funding_source_label(FundingSource f) noexcept
{
    switch (f)
    {
        case FundingSource::Cash:        return "Cash / Checking";
        case FundingSource::Investments: return "Investments";
        case FundingSource::NewDebt:     return "New Debt / Loan";
        default:                         return "Cash / Checking";
    }
}

ForecastComparison run_forecast(
    const ForecastBaseline& baseline,
    const std::vector<LifeEvent>& events,
    int start_year,
    int start_month,
    int horizon_months)
{
    if (horizon_months < 1)
        horizon_months = 1;
    if (horizon_months > 240)
        horizon_months = 240;

    ForecastComparison res;
    res.horizon_months = horizon_months;

    SimState base_st{baseline.starting_cash, baseline.starting_investments, baseline.starting_debt};
    SimState scen_st = base_st;

    res.min_scenario_cash = scen_st.cash;
    {
        char lbuf[32];
        std::snprintf(lbuf, sizeof(lbuf), "%04d-%02d", start_year, start_month);
        res.min_cash_month_label = lbuf;
    }

    // Month 0 = starting snapshot
    {
        ForecastMonthPoint p0;
        p0.month_offset = 0;
        p0.year = start_year;
        p0.month = start_month;
        p0.label = res.min_cash_month_label;
        p0.baseline_net_worth = base_st.net_worth();
        p0.scenario_net_worth = scen_st.net_worth();
        p0.delta_net_worth = 0.0;
        p0.baseline_cash = base_st.cash;
        p0.scenario_cash = scen_st.cash;
        p0.scenario_investments = scen_st.investments;
        p0.scenario_debt = scen_st.debt;
        p0.scenario_monthly_cashflow = baseline.monthly_income - baseline.monthly_expenses;
        res.points.push_back(std::move(p0));
    }

    int y = start_year;
    int m = start_month;
    for (int off = 1; off <= horizon_months; ++off)
    {
        ++m;
        if (m > 12) { m = 1; ++y; }

        double base_cf = 0.0;
        double scen_cf = 0.0;
        step_month(base_st, baseline, events, off, false, base_cf);
        step_month(scen_st, baseline, events, off, true, scen_cf);

        char lbuf[32];
        std::snprintf(lbuf, sizeof(lbuf), "%04d-%02d", y, m);

        ForecastMonthPoint pt;
        pt.month_offset = off;
        pt.year = y;
        pt.month = m;
        pt.label = lbuf;
        pt.baseline_net_worth = base_st.net_worth();
        pt.scenario_net_worth = scen_st.net_worth();
        pt.delta_net_worth = pt.scenario_net_worth - pt.baseline_net_worth;
        pt.baseline_cash = base_st.cash;
        pt.scenario_cash = scen_st.cash;
        pt.scenario_investments = scen_st.investments;
        pt.scenario_debt = scen_st.debt;
        pt.scenario_monthly_cashflow = scen_cf;

        if (pt.scenario_cash < res.min_scenario_cash)
        {
            res.min_scenario_cash = pt.scenario_cash;
            res.min_cash_month_label = pt.label;
        }
        if (pt.scenario_cash < 0.0 && res.first_negative_cash_month < 0)
            res.first_negative_cash_month = off;

        res.points.push_back(std::move(pt));
    }

    const auto& last = res.points.back();
    res.end_baseline_nw = last.baseline_net_worth;
    res.end_scenario_nw = last.scenario_net_worth;
    res.end_delta_nw = last.delta_net_worth;
    res.end_scenario_investments = last.scenario_investments;

    return res;
}

std::string serialize_events_json(const std::vector<LifeEvent>& events)
{
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& ev : events)
    {
        arr.push_back({
            {"id", ev.id},
            {"name", ev.name},
            {"enabled", ev.enabled},
            {"type", static_cast<int>(ev.type)},
            {"amount", ev.amount},
            {"start_month_offset", ev.start_month_offset},
            {"duration_months", ev.duration_months},
            {"funding", static_cast<int>(ev.funding)}
        });
    }
    return arr.dump(2);
}

std::vector<LifeEvent> deserialize_events_json(const std::string& json_text)
{
    std::vector<LifeEvent> out;
    if (json_text.empty())
        return out;
    try
    {
        auto arr = nlohmann::json::parse(json_text);
        if (!arr.is_array())
            return out;
        for (const auto& item : arr)
        {
            LifeEvent ev;
            ev.id = item.value("id", "");
            ev.name = item.value("name", "");
            ev.enabled = item.value("enabled", true);
            int tp = item.value("type", 0);
            if (tp < 0 || tp > 3) tp = 0;
            ev.type = static_cast<LifeEventType>(tp);
            ev.amount = item.value("amount", 0.0);
            ev.start_month_offset = item.value("start_month_offset", 1);
            ev.duration_months = item.value("duration_months", 0);
            int fn = item.value("funding", 0);
            if (fn < 0 || fn > 2) fn = 0;
            ev.funding = static_cast<FundingSource>(fn);
            if (!ev.name.empty())
                out.push_back(std::move(ev));
        }
    }
    catch (...)
    {
        return {};
    }
    return out;
}

} // namespace gnc::forecast
