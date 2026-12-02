/********************************************************************
 * gnc-forecast-engine.hpp -- Pure C++17 analytics engine for       *
 * 1-to-10 Year Net Worth & Cashflow Forecasting ("What-If" Sandbox).*
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#ifndef GNC_FORECAST_ENGINE_HPP
#define GNC_FORECAST_ENGINE_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace gnc::forecast {

enum class LifeEventType
{
    OneTimeExpense = 0,
    OneTimeIncome = 1,
    RecurringExpenseDelta = 2,
    RecurringIncomeDelta = 3
};

enum class FundingSource
{
    Cash = 0,
    Investments = 1,
    NewDebt = 2
};

struct ForecastBaseline
{
    double starting_cash = 0.0;
    double starting_investments = 0.0;
    double starting_debt = 0.0;      // Positive magnitude
    double monthly_income = 0.0;
    double monthly_expenses = 0.0;   // Positive magnitude
    double annual_invest_return_pct = 7.0;
    double annual_cash_yield_pct = 3.5;
    double annual_debt_apr_pct = 6.0;
    double annual_inflation_pct = 2.5;
    double cash_sweep_floor = 0.0;   // If >0, excess cash above floor sweeps into investments
};

struct LifeEvent
{
    std::string id;
    std::string name;
    bool enabled = true;
    LifeEventType type = LifeEventType::OneTimeExpense;
    double amount = 0.0;             // Positive magnitude (or signed delta for recurring)
    int start_month_offset = 1;      // 0 = current month, 1 = next month, etc.
    int duration_months = 0;         // For recurring: 0 = ongoing through horizon, >0 = N months
    FundingSource funding = FundingSource::Cash;
};

struct ForecastMonthPoint
{
    int month_offset = 0;
    int year = 0;
    int month = 0;
    std::string label;               // "YYYY-MM"

    double baseline_net_worth = 0.0;
    double scenario_net_worth = 0.0;
    double delta_net_worth = 0.0;

    double baseline_cash = 0.0;
    double scenario_cash = 0.0;
    double scenario_investments = 0.0;
    double scenario_debt = 0.0;
    double scenario_monthly_cashflow = 0.0;
};

struct ForecastComparison
{
    int horizon_months = 60;
    double end_baseline_nw = 0.0;
    double end_scenario_nw = 0.0;
    double end_delta_nw = 0.0;
    double end_scenario_investments = 0.0;
    double min_scenario_cash = 0.0;
    std::string min_cash_month_label;
    int first_negative_cash_month = -1; // -1 if cash never drops below 0
    std::vector<ForecastMonthPoint> points;
};

const char* event_type_label(LifeEventType t) noexcept;
const char* funding_source_label(FundingSource f) noexcept;

/** Run Baseline vs. What-If Scenario forecast over horizon_months. */
ForecastComparison run_forecast(
    const ForecastBaseline& baseline,
    const std::vector<LifeEvent>& events,
    int start_year,
    int start_month,
    int horizon_months = 60);

/** Serialize/deserialize What-If life events to/from JSON. */
std::string serialize_events_json(const std::vector<LifeEvent>& events);
std::vector<LifeEvent> deserialize_events_json(const std::string& json_text);

} // namespace gnc::forecast

#endif // GNC_FORECAST_ENGINE_HPP
