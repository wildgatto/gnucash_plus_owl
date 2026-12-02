/********************************************************************
 * gnc-smart-rules-engine.cpp -- Pure C++17 deterministic Smart     *
 * Rules engine + local Ollama structured-output batch categorizer  *
 * helpers for GnuCash + Owl.                                       *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#include "gnc-smart-rules-engine.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numeric>
#include <regex>
#include <unordered_set>

#include <nlohmann/json.hpp>

namespace gnc::rules {

namespace {

std::string to_lower(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool pattern_matches(const SmartRule& rule, const std::string& haystack)
{
    if (rule.pattern.empty() || haystack.empty())
        return false;
    if (rule.is_regex)
    {
        try
        {
            std::regex rx(rule.pattern, std::regex_constants::ECMAScript | std::regex_constants::icase);
            return std::regex_search(haystack, rx);
        }
        catch (const std::regex_error&)
        {
            return false;
        }
    }
    return to_lower(haystack).find(to_lower(rule.pattern)) != std::string::npos;
}

} // namespace

RuleMatchResult evaluate_rules(const std::vector<SmartRule>& rules,
                               const std::string& payee,
                               const std::string& memo,
                               double abs_amount)
{
    RuleMatchResult res;
    if (rules.empty())
        return res;

    std::vector<size_t> order(rules.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return rules[a].priority < rules[b].priority;
    });

    const double amt = std::abs(abs_amount);
    for (size_t idx : order)
    {
        const auto& r = rules[idx];
        if (!r.enabled || r.pattern.empty())
            continue;
        if (r.min_amount > 0.0 && amt + 1e-6 < r.min_amount)
            continue;
        if (r.max_amount > 0.0 && amt - 1e-6 > r.max_amount)
            continue;

        bool hit = pattern_matches(r, payee);
        if (!hit && r.match_memo && !memo.empty())
            hit = pattern_matches(r, memo);

        if (hit)
        {
            res.matched = true;
            res.rule_index = static_cast<int>(idx);
            res.rule_name = r.name;
            res.clean_payee = r.rename_payee;
            res.target_account = r.target_account;
            res.memo_override = r.memo_override;
            return res;
        }
    }
    return res;
}

std::string serialize_rules_json(const std::vector<SmartRule>& rules)
{
    using json = nlohmann::json;
    json arr = json::array();
    for (const auto& r : rules)
    {
        arr.push_back({
            {"id", r.id},
            {"enabled", r.enabled},
            {"priority", r.priority},
            {"name", r.name},
            {"pattern", r.pattern},
            {"is_regex", r.is_regex},
            {"match_memo", r.match_memo},
            {"min_amount", r.min_amount},
            {"max_amount", r.max_amount},
            {"rename_payee", r.rename_payee},
            {"target_account", r.target_account},
            {"memo_override", r.memo_override},
            {"hit_count", r.hit_count}
        });
    }
    json root = {{"version", 1}, {"rules", std::move(arr)}};
    return root.dump(2);
}

bool deserialize_rules_json(const std::string& json_text,
                            std::vector<SmartRule>& out_rules)
{
    const auto j = nlohmann::json::parse(json_text, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("rules") || !j["rules"].is_array())
        return false;

    std::vector<SmartRule> parsed;
    int seq = 1;
    for (const auto& item : j["rules"])
    {
        if (!item.is_object())
            continue;
        SmartRule r;
        r.id = item.value("id", "rule_" + std::to_string(seq++));
        r.enabled = item.value("enabled", true);
        r.priority = item.value("priority", 100);
        r.name = item.value("name", "");
        r.pattern = item.value("pattern", "");
        r.is_regex = item.value("is_regex", false);
        r.match_memo = item.value("match_memo", true);
        r.min_amount = item.value("min_amount", 0.0);
        r.max_amount = item.value("max_amount", 0.0);
        r.rename_payee = item.value("rename_payee", "");
        r.target_account = item.value("target_account", "");
        r.memo_override = item.value("memo_override", "");
        r.hit_count = item.value("hit_count", 0);
        if (!r.pattern.empty())
            parsed.push_back(std::move(r));
    }
    out_rules = std::move(parsed);
    return true;
}

std::vector<SmartRule> build_starter_rules()
{
    return {
        {"starter_1", true, 10, "Netflix Cleanup", "netflix", false, true, 0.0, 0.0, "Netflix", "", "", 0},
        {"starter_2", true, 20, "Publix Groceries", "publix", false, true, 0.0, 0.0, "Publix", "", "", 0},
        {"starter_3", true, 30, "Sam's Club Cleanup", "sam'?s\\s*club", true, true, 0.0, 0.0, "Sam's Club", "", "", 0},
        {"starter_4", true, 40, "Amazon Cleanup", "amzn|amazon", true, true, 0.0, 0.0, "Amazon", "", "", 0},
        {"starter_5", true, 50, "Planet Fitness", "planet\\s*fitness", true, true, 0.0, 0.0, "Planet Fitness", "", "", 0},
    };
}

std::string build_ollama_categorize_request(
    const std::string& model,
    const std::vector<AiCatItem>& items,
    const std::vector<std::string>& candidate_accounts)
{
    using json = nlohmann::json;

    json tx_arr = json::array();
    for (const auto& it : items)
    {
        tx_arr.push_back({
            {"id", it.id},
            {"payee", it.payee},
            {"memo", it.memo},
            {"amount", it.amount}
        });
    }

    json acct_arr = json::array();
    for (const auto& a : candidate_accounts)
        acct_arr.push_back(a);

    const std::string sys_prompt =
        "You are a fast, deterministic personal-finance transaction categorizer. "
        "For each input transaction, clean up cryptic bank/OFX payee text into a concise merchant name "
        "(`clean_payee`), choose the single best matching account from the provided `allowed_accounts` list "
        "(`account`), and return a confidence score between 0.0 and 1.0 (`confidence`). "
        "Never invent an account name outside `allowed_accounts`.";

    json user_obj = {
        {"allowed_accounts", acct_arr},
        {"transactions", tx_arr}
    };

    json account_prop = {{"type", "string"}};
    if (!candidate_accounts.empty() && candidate_accounts.size() <= 150)
        account_prop["enum"] = acct_arr;

    json schema = {
        {"type", "object"},
        {"properties", {
            {"results", {
                {"type", "array"},
                {"items", {
                    {"type", "object"},
                    {"properties", {
                        {"id", {{"type", "integer"}}},
                        {"clean_payee", {{"type", "string"}}},
                        {"account", account_prop},
                        {"confidence", {{"type", "number"}}}
                    }},
                    {"required", json::array({"id", "clean_payee", "account", "confidence"})}
                }}
            }}
        }},
        {"required", json::array({"results"})}
    };

    json req = {
        {"model", model},
        {"stream", false},
        {"format", std::move(schema)},
        {"options", {
            {"temperature", 0.0},
            {"num_predict", 2048}
        }},
        {"messages", json::array({
            {{"role", "system"}, {"content", sys_prompt}},
            {{"role", "user"}, {"content", user_obj.dump()}}
        })}
    };
    return req.dump();
}

std::vector<AiCatSuggestion> parse_ollama_categorize_response(
    const std::string& response_json,
    const std::vector<std::string>& valid_accounts)
{
    std::vector<AiCatSuggestion> out;
    const auto outer = nlohmann::json::parse(response_json, nullptr, false);
    if (outer.is_discarded() || !outer.is_object())
        return out;

    std::string content;
    if (outer.contains("message") && outer["message"].is_object() &&
        outer["message"].contains("content") && outer["message"]["content"].is_string())
        content = outer["message"]["content"].get<std::string>();
    else if (outer.contains("response") && outer["response"].is_string())
        content = outer["response"].get<std::string>();
    else if (outer.contains("results") && outer["results"].is_array())
        content = response_json;
    else
        return out;

    const auto inner = nlohmann::json::parse(content, nullptr, false);
    if (inner.is_discarded() || !inner.is_object() || !inner.contains("results") || !inner["results"].is_array())
        return out;

    std::unordered_set<std::string> allowed(valid_accounts.begin(), valid_accounts.end());
    const bool enforce_allowed = !allowed.empty();

    for (const auto& item : inner["results"])
    {
        if (!item.is_object())
            continue;
        if (!item.contains("id") || !item["id"].is_number_integer())
            continue;
        AiCatSuggestion s;
        s.id = item["id"].get<int>();
        s.clean_payee = item.value("clean_payee", "");
        s.account = item.value("account", "");
        s.confidence = std::clamp(item.value("confidence", 0.0), 0.0, 1.0);
        if (enforce_allowed && !s.account.empty() && allowed.find(s.account) == allowed.end())
            s.account.clear(); // Reject hallucinated account name
        if (!s.clean_payee.empty() || !s.account.empty())
            out.push_back(std::move(s));
    }
    return out;
}

} // namespace gnc::rules
