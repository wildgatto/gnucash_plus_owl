/********************************************************************
 * gnc-smart-rules-engine.hpp -- Pure C++17 deterministic Smart     *
 * Rules engine + local Ollama structured-output batch categorizer  *
 * helpers for GnuCash + Owl.                                       *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#ifndef GNC_SMART_RULES_ENGINE_HPP
#define GNC_SMART_RULES_ENGINE_HPP

#include <string>
#include <vector>

namespace gnc::rules {

struct SmartRule
{
    std::string id;
    bool enabled = true;
    int priority = 100;             // Lower value evaluates first
    std::string name;
    std::string pattern;            // Case-insensitive substring or ECMAScript regex
    bool is_regex = false;
    bool match_memo = true;
    double min_amount = 0.0;        // 0.0 = no lower bound
    double max_amount = 0.0;        // 0.0 = no upper bound
    std::string rename_payee;       // Optional clean payee description
    std::string target_account;     // Optional full GnuCash account name (e.g. "Expenses:Groceries")
    std::string memo_override;      // Optional split memo override
    int hit_count = 0;
};

struct RuleMatchResult
{
    bool matched = false;
    int rule_index = -1;
    std::string rule_name;
    std::string clean_payee;
    std::string target_account;
    std::string memo_override;
};

struct AiCatItem
{
    int id = 0;
    std::string payee;
    std::string memo;
    double amount = 0.0;
};

struct AiCatSuggestion
{
    int id = 0;
    std::string clean_payee;
    std::string account;
    double confidence = 0.0;
};

/** Evaluate enabled rules (ordered by priority) against a transaction's payee, memo, and absolute amount. */
RuleMatchResult evaluate_rules(const std::vector<SmartRule>& rules,
                               const std::string& payee,
                               const std::string& memo,
                               double abs_amount);

/** Serialize rules list to pretty-printed JSON. */
std::string serialize_rules_json(const std::vector<SmartRule>& rules);

/** Deserialize rules list from JSON (returns false if JSON is malformed). */
bool deserialize_rules_json(const std::string& json_text,
                            std::vector<SmartRule>& out_rules);

/** Build a Starter Rules template covering common bank/subscription cleanups. */
std::vector<SmartRule> build_starter_rules();

/**
 * Build an Ollama /api/chat JSON request using Ollama's native structured-output
 * JSON Schema (`format`) to constrain results to valid GnuCash accounts.
 */
std::string build_ollama_categorize_request(
    const std::string& model,
    const std::vector<AiCatItem>& items,
    const std::vector<std::string>& candidate_accounts);

/**
 * Parse an Ollama /api/chat structured JSON response and filter out any hallucinated
 * accounts not present in `valid_accounts`.
 */
std::vector<AiCatSuggestion> parse_ollama_categorize_response(
    const std::string& response_json,
    const std::vector<std::string>& valid_accounts);

} // namespace gnc::rules

#endif // GNC_SMART_RULES_ENGINE_HPP
