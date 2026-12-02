#include <gtest/gtest.h>
#include "../gnc-forecast-engine.hpp"

using namespace gnc::forecast;

TEST(ForecastEngineTest, BaselineWithoutEventsCompoundsAndSweeps)
{
    ForecastBaseline base;
    base.starting_cash = 10000.0;
    base.starting_investments = 100000.0;
    base.starting_debt = 0.0;
    base.monthly_income = 8000.0;
    base.monthly_expenses = 6000.0;
    base.annual_invest_return_pct = 0.0;
    base.annual_cash_yield_pct = 0.0;
    base.annual_inflation_pct = 0.0;
    base.cash_sweep_floor = 12000.0;

    auto res = run_forecast(base, {}, 2026, 12, 12);
    ASSERT_EQ(res.points.size(), 13u); // month 0..12

    // +2000/mo * 12 = +24,000 => cash stays at 12,000 floor, investments grow by 22,000
    EXPECT_NEAR(res.points.back().baseline_cash, 12000.0, 1e-4);
    EXPECT_NEAR(res.end_scenario_investments, 122000.0, 1e-4);
    EXPECT_NEAR(res.end_baseline_nw, 134000.0, 1e-4);
    EXPECT_NEAR(res.end_delta_nw, 0.0, 1e-4);
}

TEST(ForecastEngineTest, ModelsOneTimeAndRecurringWhatIfEventsAndCashCrunch)
{
    ForecastBaseline base;
    base.starting_cash = 20000.0;
    base.starting_investments = 50000.0;
    base.starting_debt = 0.0;
    base.monthly_income = 6000.0;
    base.monthly_expenses = 5000.0; // +1000/mo surplus
    base.annual_invest_return_pct = 0.0;
    base.annual_cash_yield_pct = 0.0;
    base.annual_debt_apr_pct = 0.0;
    base.annual_inflation_pct = 0.0;

    std::vector<LifeEvent> events = {
        {"e1", "Buy Car (Cash)", true, LifeEventType::OneTimeExpense, 25000.0, 2, 0, FundingSource::Cash},
        {"e2", "Daycare", true, LifeEventType::RecurringExpenseDelta, 800.0, 1, 6, FundingSource::Cash},
        {"e3", "Disabled Bonus", false, LifeEventType::OneTimeIncome, 10000.0, 3, 0, FundingSource::Cash}
    };

    auto res = run_forecast(base, events, 2026, 12, 12);

    // Month 1: cash = 20k + (6k - 5.8k) = 20,200
    // Month 2: cash = 20,200 - 25,000 + 200 = -4,600 => first negative cash at month 2!
    EXPECT_EQ(res.first_negative_cash_month, 2);
    EXPECT_NEAR(res.min_scenario_cash, -4600.0, 1e-4);

    // Total 12m baseline NW = 70k + 12*1k = 82k
    // Scenario events: -25k one-time - 6*800 (4,800) = -29,800 => Scenario NW = 52,200
    EXPECT_NEAR(res.end_baseline_nw, 82000.0, 1e-4);
    EXPECT_NEAR(res.end_scenario_nw, 52200.0, 1e-4);
    EXPECT_NEAR(res.end_delta_nw, -29800.0, 1e-4);
}

TEST(ForecastEngineTest, SerializesAndDeserializesEventsJson)
{
    std::vector<LifeEvent> events = {
        {"ev1", "Roof Replacement", true, LifeEventType::OneTimeExpense, 18000.0, 6, 0, FundingSource::Cash},
        {"ev2", "Raise", false, LifeEventType::RecurringIncomeDelta, 750.0, 3, 0, FundingSource::Cash}
    };

    std::string json = serialize_events_json(events);
    auto restored = deserialize_events_json(json);
    ASSERT_EQ(restored.size(), 2u);
    EXPECT_EQ(restored[0].name, "Roof Replacement");
    EXPECT_TRUE(restored[0].enabled);
    EXPECT_NEAR(restored[0].amount, 18000.0, 1e-4);
    EXPECT_EQ(restored[1].name, "Raise");
    EXPECT_FALSE(restored[1].enabled);
    EXPECT_EQ(restored[1].type, LifeEventType::RecurringIncomeDelta);
}
