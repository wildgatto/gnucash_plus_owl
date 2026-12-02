/********************************************************************
 * gtest-smart-rules-engine.cpp -- Unit tests for Smart Rules &     *
 * Local Ollama Structured-Output Categorizer.                      *
 ********************************************************************/

#include <gtest/gtest.h>
#include "gnc-smart-rules-engine.hpp"

using namespace gnc::rules;

TEST(SmartRulesEngine, PriorityRegexAndAmountBounds)
{
    std::vector<SmartRule> rules = {
        {"r_low", true, 100, "Generic Amazon", "amazon", false, true, 0.0, 0.0, "Amazon", "Expenses:Shopping", "", 0},
        {"r_high", true, 10, "Amazon Prime Sub", "amzn|amazon", true, true, 14.0, 16.0, "Amazon Prime", "Expenses:Subscriptions", "Monthly Prime", 0},
        {"r_disabled", false, 1, "Disabled Rule", "amazon", false, true, 0.0, 0.0, "ShouldNotFire", "Expenses:Other", "", 0},
    };

    auto m1 = evaluate_rules(rules, "AMZN Mktp US*2K9", "", 14.99);
    ASSERT_TRUE(m1.matched);
    EXPECT_EQ(m1.rule_name, "Amazon Prime Sub");
    EXPECT_EQ(m1.clean_payee, "Amazon Prime");
    EXPECT_EQ(m1.target_account, "Expenses:Subscriptions");
    EXPECT_EQ(m1.memo_override, "Monthly Prime");

    auto m2 = evaluate_rules(rules, "AMAZON.COM*8812", "", 84.50);
    ASSERT_TRUE(m2.matched);
    EXPECT_EQ(m2.rule_name, "Generic Amazon");
    EXPECT_EQ(m2.target_account, "Expenses:Shopping");

    auto m3 = evaluate_rules(rules, "PUBLIX #412", "", 65.00);
    EXPECT_FALSE(m3.matched);
}

TEST(SmartRulesEngine, JsonPersistenceRoundTrip)
{
    auto starter = build_starter_rules();
    starter[0].target_account = "Expenses:Entertainment:Streaming";
    starter[0].hit_count = 7;

    std::string js = serialize_rules_json(starter);
    std::vector<SmartRule> loaded;
    ASSERT_TRUE(deserialize_rules_json(js, loaded));
    ASSERT_EQ(loaded.size(), starter.size());
    EXPECT_EQ(loaded[0].name, "Netflix Cleanup");
    EXPECT_EQ(loaded[0].target_account, "Expenses:Entertainment:Streaming");
    EXPECT_EQ(loaded[0].hit_count, 7);
    EXPECT_TRUE(loaded[2].is_regex);

    std::vector<SmartRule> bad;
    EXPECT_FALSE(deserialize_rules_json("{bad json", bad));
}

TEST(SmartRulesEngine, OllamaStructuredRequestAndHallucinationFilter)
{
    std::vector<AiCatItem> items = {
        {0, "POS DEBIT-DC 3355 PUBLIX #412", "GROCERY", 112.40},
        {1, "UNKNOWN CRYPTO VENDOR", "", 50.00},
    };
    std::vector<std::string> valid_accts = {
        "Expenses:Groceries",
        "Expenses:Dining",
        "Expenses:Utilities"
    };

    std::string req = build_ollama_categorize_request("qwen3:8b", items, valid_accts);
    EXPECT_NE(req.find("\"model\":\"qwen3:8b\""), std::string::npos);
    EXPECT_NE(req.find("\"format\""), std::string::npos);
    EXPECT_NE(req.find("Expenses:Groceries"), std::string::npos);

    std::string fake_resp =
        R"({"message":{"role":"assistant","content":"{\"results\":[)"
        R"({\"id\":0,\"clean_payee\":\"Publix\",\"account\":\"Expenses:Groceries\",\"confidence\":0.96},)"
        R"({\"id\":1,\"clean_payee\":\"Unknown Vendor\",\"account\":\"Expenses:Hallucinated\",\"confidence\":0.80}]}"}})";

    auto out = parse_ollama_categorize_response(fake_resp, valid_accts);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].clean_payee, "Publix");
    EXPECT_EQ(out[0].account, "Expenses:Groceries");
    EXPECT_NEAR(out[0].confidence, 0.96, 1e-3);

    // Hallucinated account must be stripped to empty string
    EXPECT_EQ(out[1].clean_payee, "Unknown Vendor");
    EXPECT_TRUE(out[1].account.empty());
}
TEST(SmartRulesEngine, OllamaMarkdownFenceStringIdAndLeafAccountFallback)
{
    std::vector<std::string> valid_accts = {
        "Expenses:Food:Groceries",
        "Expenses:Auto:Fuel"
    };
    std::string req = build_ollama_categorize_request("qwen3:8b", {{0, "PUBLIX #412", "", 55.0}}, valid_accts);
    EXPECT_NE(req.find("\"think\":false"), std::string::npos);
    EXPECT_NE(req.find("\"format\":\"json\""), std::string::npos);

    std::string fenced_resp =
        R"({"message":{"role":"assistant","content":"```json\n{\"results\":[{\"id\":\"0\",\"clean_payee\":\"Publix\",\"account\":\"Groceries\",\"confidence\":0.91}]}\n```"}})";
    auto out = parse_ollama_categorize_response(fenced_resp, valid_accts);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].id, 0);
    EXPECT_EQ(out[0].clean_payee, "Publix");
    EXPECT_EQ(out[0].account, "Expenses:Food:Groceries");
}
