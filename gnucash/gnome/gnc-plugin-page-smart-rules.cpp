/********************************************************************
 * gnc-plugin-page-smart-rules.cpp -- Smart Rules Manager &         *
 * Optional Local Ollama QFX Categorizer page for GnuCash + Owl.    *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#include <config.h>

#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <gio/gio.h>
#include <libsoup/soup.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

#include "Account.h"
#include "Split.h"
#include "Transaction.h"
#include "gnc-component-manager.h"
#include "gnc-filepath-utils.h"
#include "gnc-icons.h"
#include "gnc-plugin-page-smart-rules.h"
#include "gnc-session.h"
#include "gnc-smart-rules-engine.hpp"
#include "gnc-ui-util.h"

using namespace gnc::rules;

namespace {

std::string smart_rules_file_path()
{
    gchar* p = gnc_build_userdata_path("smart-rules.json");
    std::string out = p ? p : "";
    g_free(p);
    return out;
}

std::string smart_rules_ai_conf_path()
{
    gchar* p = gnc_build_userdata_path("smart-rules-ai.conf");
    std::string out = p ? p : "";
    g_free(p);
    return out;
}

bool load_rules_from_disk(std::vector<SmartRule>& out_rules)
{
    std::string path = smart_rules_file_path();
    if (path.empty() || !g_file_test(path.c_str(), G_FILE_TEST_IS_REGULAR))
        return false;
    gchar* contents = nullptr;
    gsize len = 0;
    if (!g_file_get_contents(path.c_str(), &contents, &len, nullptr))
        return false;
    bool ok = deserialize_rules_json(std::string(contents, len), out_rules);
    g_free(contents);
    return ok;
}

bool save_rules_to_disk(const std::vector<SmartRule>& rules)
{
    std::string path = smart_rules_file_path();
    if (path.empty())
        return false;
    if (gchar* dir = g_path_get_dirname(path.c_str()))
    {
        g_mkdir_with_parents(dir, 0700);
        g_free(dir);
    }
    std::string payload = serialize_rules_json(rules);
    const gboolean ok = g_file_set_contents(path.c_str(), payload.c_str(),
                                            static_cast<gssize>(payload.size()), nullptr);
    if (ok)
        g_chmod(path.c_str(), 0600);
    return ok != FALSE;
}

std::string fmt_money(double v)
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "$%.2f", v);
    return buf;
}

std::vector<std::string> collect_book_target_accounts()
{
    std::vector<std::string> out;
    QofBook* book = gnc_get_current_book();
    if (!book) return out;
    Account* root = gnc_book_get_root_account(book);
    if (!root) return out;

    GList* all = gnc_account_get_descendants_sorted(root);
    for (GList* n = all; n; n = n->next)
    {
        Account* a = GNC_ACCOUNT(n->data);
        if (!a || xaccAccountGetPlaceholder(a)) continue;
        GNCAccountType t = xaccAccountGetType(a);
        if (t == ACCT_TYPE_EXPENSE || t == ACCT_TYPE_INCOME)
        {
            if (gchar* fn = gnc_account_get_full_name(a))
            {
                out.emplace_back(fn);
                g_free(fn);
            }
        }
    }
    g_list_free(all);
    return out;
}

struct QueueRow
{
    bool apply = false;
    Transaction* trans = nullptr;
    Split* imbalance_split = nullptr;
    std::string date_str;
    std::string raw_payee;
    std::string memo;
    double amount = 0.0;
    std::string suggested_payee;
    std::string suggested_account;
    std::string source_tier; // "Tier 1: Smart Rule", "Tier 3: Local Ollama", "Tier 4: Manual"
    double confidence = 0.0;
};

struct SmartRulesPageState
{
    std::vector<SmartRule> rules;
    std::vector<std::string> book_accounts;
    std::vector<QueueRow> queue;
    SoupSession* soup = nullptr;
    GCancellable* ai_cancel = nullptr;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);

    SmartRulesPageState()
    {
        soup = soup_session_new();
        soup_session_set_timeout(soup, 15);
    }

    ~SmartRulesPageState()
    {
        *alive = false;
        if (ai_cancel)
        {
            g_cancellable_cancel(ai_cancel);
            g_object_unref(ai_cancel);
            ai_cancel = nullptr;
        }
        if (soup)
        {
            soup_session_abort(soup);
            g_object_unref(soup);
            soup = nullptr;
        }
    }
};

struct GncPluginPageSmartRulesPrivate
{
    GncPluginPageSmartRules* owner_page = nullptr;
    GtkWidget* root_widget = nullptr;
    GtkLabel* lbl_status = nullptr;

    // Tab 1: Smart Rules Manager
    GtkListStore* rules_store = nullptr;
    GtkTreeView* rules_tv = nullptr;
    GtkEntry* entry_name = nullptr;
    GtkEntry* entry_pattern = nullptr;
    GtkCheckButton* chk_regex = nullptr;
    GtkCheckButton* chk_match_memo = nullptr;
    GtkSpinButton* spin_priority = nullptr;
    GtkSpinButton* spin_min_amt = nullptr;
    GtkSpinButton* spin_max_amt = nullptr;
    GtkEntry* entry_rename = nullptr;
    GtkComboBoxText* combo_account = nullptr;
    GtkEntry* entry_memo = nullptr;
    GtkEntry* entry_test_payee = nullptr;
    GtkSpinButton* spin_test_amt = nullptr;
    GtkLabel* lbl_test_result = nullptr;
    int selected_rule_idx = -1;

    // Tab 2: Local Ollama Categorizer & Uncategorized Queue
    GtkCheckButton* chk_enable_ollama = nullptr;
    GtkEntry* entry_ollama_url = nullptr;
    GtkComboBoxText* combo_ollama_model = nullptr;
    GtkEntry* entry_ollama_model = nullptr;
    GtkSpinButton* spin_timeout_sec = nullptr;
    GtkSpinButton* spin_min_conf = nullptr;
    GtkLabel* lbl_ai_banner = nullptr;
    GtkWidget* btn_run_ollama = nullptr;
    GtkListStore* queue_store = nullptr;
    GtkTreeView* queue_tv = nullptr;

    SmartRulesPageState* state = nullptr;
};

static void
populate_account_combo(GtkComboBoxText* combo, const std::vector<std::string>& accts)
{
    if (!combo) return;
    gtk_combo_box_text_remove_all(combo);
    gtk_combo_box_text_append_text(combo, "(Keep / Do Not Recategorize)");
    for (const auto& a : accts)
        gtk_combo_box_text_append_text(combo, a.c_str());
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
}

static std::string
get_combo_account(GtkComboBoxText* combo)
{
    if (!combo) return "";
    gchar* s = gtk_combo_box_text_get_active_text(combo);
    std::string out = s ? s : "";
    g_free(s);
    if (out == "(Keep / Do Not Recategorize)")
        return "";
    return out;
}

static void
set_combo_account(GtkComboBoxText* combo, const std::string& target)
{
    if (!combo) return;
    if (target.empty())
    {
        gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
        return;
    }
    GtkTreeModel* m = gtk_combo_box_get_model(GTK_COMBO_BOX(combo));
    GtkTreeIter it;
    int idx = 0;
    bool valid = gtk_tree_model_get_iter_first(m, &it);
    while (valid)
    {
        gchar* val = nullptr;
        gtk_tree_model_get(m, &it, 0, &val, -1);
        if (val && target == val)
        {
            g_free(val);
            gtk_combo_box_set_active(GTK_COMBO_BOX(combo), idx);
            return;
        }
        g_free(val);
        valid = gtk_tree_model_iter_next(m, &it);
        ++idx;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
}

static void
refresh_rules_store(GncPluginPageSmartRulesPrivate* priv)
{
    if (!priv || !priv->rules_store || !priv->state)
        return;
    gtk_list_store_clear(priv->rules_store);
    for (size_t i = 0; i < priv->state->rules.size(); ++i)
    {
        const auto& r = priv->state->rules[i];
        std::string amt_rng = "Any";
        if (r.min_amount > 0.0 || r.max_amount > 0.0)
        {
            amt_rng = (r.min_amount > 0.0 ? fmt_money(r.min_amount) : "$0") +
                      " – " +
                      (r.max_amount > 0.0 ? fmt_money(r.max_amount) : "∞");
        }
        GtkTreeIter it;
        gtk_list_store_append(priv->rules_store, &it);
        gtk_list_store_set(priv->rules_store, &it,
                           0, static_cast<gint>(i),
                           1, r.enabled ? TRUE : FALSE,
                           2, r.priority,
                           3, r.name.c_str(),
                           4, r.pattern.c_str(),
                           5, r.is_regex ? "Regex" : "Contains",
                           6, amt_rng.c_str(),
                           7, r.rename_payee.c_str(),
                           8, r.target_account.c_str(),
                           9, r.hit_count,
                           -1);
    }
}

static void
refresh_queue_store(GncPluginPageSmartRulesPrivate* priv)
{
    if (!priv || !priv->queue_store || !priv->state)
        return;
    gtk_list_store_clear(priv->queue_store);
    for (size_t i = 0; i < priv->state->queue.size(); ++i)
    {
        const auto& q = priv->state->queue[i];
        char conf_buf[24];
        if (q.confidence > 0.0)
            std::snprintf(conf_buf, sizeof(conf_buf), "%.0f%%", q.confidence * 100.0);
        else
            std::snprintf(conf_buf, sizeof(conf_buf), "—");
        const char* color = (q.source_tier.find("Tier 1") != std::string::npos) ? "#1b7a3d"
                          : (q.source_tier.find("Tier 3") != std::string::npos) ? "#1565c0"
                          : "#6d4c41";
        GtkTreeIter it;
        gtk_list_store_append(priv->queue_store, &it);
        gtk_list_store_set(priv->queue_store, &it,
                           0, static_cast<gint>(i),
                           1, q.apply ? TRUE : FALSE,
                           2, q.date_str.c_str(),
                           3, q.raw_payee.c_str(),
                           4, fmt_money(q.amount).c_str(),
                           5, q.suggested_payee.c_str(),
                           6, q.suggested_account.c_str(),
                           7, q.source_tier.c_str(),
                           8, conf_buf,
                           9, color,
                           -1);
    }
}

static void
save_ai_prefs(GncPluginPageSmartRulesPrivate* priv)
{
    if (!priv || !priv->root_widget) return;
    std::string path = smart_rules_ai_conf_path();
    if (path.empty()) return;
    GKeyFile* kf = g_key_file_new();
    g_key_file_set_boolean(kf, "OllamaCategorizer", "enabled",
                           gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(priv->chk_enable_ollama)));
    g_key_file_set_string(kf, "OllamaCategorizer", "endpoint",
                          gtk_entry_get_text(priv->entry_ollama_url));
    g_key_file_set_string(kf, "OllamaCategorizer", "model",
                          gtk_entry_get_text(priv->entry_ollama_model));
    g_key_file_set_integer(kf, "OllamaCategorizer", "timeout_sec",
                           gtk_spin_button_get_value_as_int(priv->spin_timeout_sec));
    g_key_file_set_double(kf, "OllamaCategorizer", "min_confidence",
                          gtk_spin_button_get_value(priv->spin_min_conf));
    if (gchar* dir = g_path_get_dirname(path.c_str()))
    {
        g_mkdir_with_parents(dir, 0700);
        g_free(dir);
    }
    g_key_file_save_to_file(kf, path.c_str(), nullptr);
    g_chmod(path.c_str(), 0600);
    g_key_file_free(kf);
}

static void
load_ai_prefs(GncPluginPageSmartRulesPrivate* priv)
{
    if (!priv || !priv->root_widget) return;
    std::string path = smart_rules_ai_conf_path();
    GKeyFile* kf = g_key_file_new();
    if (!path.empty() && g_key_file_load_from_file(kf, path.c_str(), G_KEY_FILE_NONE, nullptr))
    {
        GError* err = nullptr;
        gboolean en = g_key_file_get_boolean(kf, "OllamaCategorizer", "enabled", &err);
        if (!err) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_enable_ollama), en);
        else g_clear_error(&err);

        if (gchar* ep = g_key_file_get_string(kf, "OllamaCategorizer", "endpoint", nullptr))
        {
            if (*ep) gtk_entry_set_text(priv->entry_ollama_url, ep);
            g_free(ep);
        }
        if (gchar* md = g_key_file_get_string(kf, "OllamaCategorizer", "model", nullptr))
        {
            if (*md) gtk_entry_set_text(priv->entry_ollama_model, md);
            g_free(md);
        }
        int to = g_key_file_get_integer(kf, "OllamaCategorizer", "timeout_sec", &err);
        if (!err) gtk_spin_button_set_value(priv->spin_timeout_sec, std::clamp(to, 2, 60));
        else g_clear_error(&err);

        double mc = g_key_file_get_double(kf, "OllamaCategorizer", "min_confidence", &err);
        if (!err) gtk_spin_button_set_value(priv->spin_min_conf, std::clamp(mc, 0.1, 1.0));
        else g_clear_error(&err);
    }
    g_key_file_free(kf);
}

// --- Tab 1 Callbacks ---

static void
on_rule_toggled(GtkCellRendererToggle*, gchar* path_str, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    GtkTreePath* path = gtk_tree_path_new_from_string(path_str);
    GtkTreeIter it;
    if (gtk_tree_model_get_iter(GTK_TREE_MODEL(priv->rules_store), &it, path))
    {
        gint idx = -1;
        gtk_tree_model_get(GTK_TREE_MODEL(priv->rules_store), &it, 0, &idx, -1);
        if (idx >= 0 && idx < static_cast<gint>(priv->state->rules.size()))
        {
            priv->state->rules[static_cast<size_t>(idx)].enabled =
                !priv->state->rules[static_cast<size_t>(idx)].enabled;
            save_rules_to_disk(priv->state->rules);
            refresh_rules_store(priv);
        }
    }
    gtk_tree_path_free(path);
}

static void
on_rule_sel_changed(GtkTreeSelection* sel, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    GtkTreeModel* m = nullptr;
    GtkTreeIter it;
    if (gtk_tree_selection_get_selected(sel, &m, &it))
    {
        gint idx = -1;
        gtk_tree_model_get(m, &it, 0, &idx, -1);
        if (idx >= 0 && idx < static_cast<gint>(priv->state->rules.size()))
        {
            priv->selected_rule_idx = idx;
            const auto& r = priv->state->rules[static_cast<size_t>(idx)];
            gtk_entry_set_text(priv->entry_name, r.name.c_str());
            gtk_entry_set_text(priv->entry_pattern, r.pattern.c_str());
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_regex), r.is_regex);
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_match_memo), r.match_memo);
            gtk_spin_button_set_value(priv->spin_priority, r.priority);
            gtk_spin_button_set_value(priv->spin_min_amt, r.min_amount);
            gtk_spin_button_set_value(priv->spin_max_amt, r.max_amount);
            gtk_entry_set_text(priv->entry_rename, r.rename_payee.c_str());
            set_combo_account(priv->combo_account, r.target_account);
            gtk_entry_set_text(priv->entry_memo, r.memo_override.c_str());
        }
    }
}

static SmartRule
read_rule_from_editor(GncPluginPageSmartRulesPrivate* priv)
{
    SmartRule r;
    r.name = gtk_entry_get_text(priv->entry_name);
    r.pattern = gtk_entry_get_text(priv->entry_pattern);
    if (r.name.empty()) r.name = r.pattern;
    r.is_regex = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(priv->chk_regex));
    r.match_memo = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(priv->chk_match_memo));
    r.priority = gtk_spin_button_get_value_as_int(priv->spin_priority);
    r.min_amount = gtk_spin_button_get_value(priv->spin_min_amt);
    r.max_amount = gtk_spin_button_get_value(priv->spin_max_amt);
    r.rename_payee = gtk_entry_get_text(priv->entry_rename);
    r.target_account = get_combo_account(priv->combo_account);
    r.memo_override = gtk_entry_get_text(priv->entry_memo);
    return r;
}

static void
on_rule_add_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    SmartRule r = read_rule_from_editor(priv);
    if (r.pattern.empty())
    {
        gtk_label_set_text(priv->lbl_status, _("Enter a payee/memo match pattern first."));
        return;
    }
    r.id = "rule_" + std::to_string(static_cast<long long>(std::time(nullptr))) + "_" +
           std::to_string(priv->state->rules.size());
    priv->state->rules.push_back(std::move(r));
    priv->selected_rule_idx = static_cast<int>(priv->state->rules.size()) - 1;
    save_rules_to_disk(priv->state->rules);
    refresh_rules_store(priv);
    gtk_label_set_text(priv->lbl_status, _("Added Smart Rule (active on future QFX imports)."));
}

static void
on_rule_update_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    if (priv->selected_rule_idx < 0 || priv->selected_rule_idx >= static_cast<gint>(priv->state->rules.size()))
        return;
    auto& dst = priv->state->rules[static_cast<size_t>(priv->selected_rule_idx)];
    SmartRule r = read_rule_from_editor(priv);
    if (r.pattern.empty()) return;
    r.id = dst.id;
    r.enabled = dst.enabled;
    r.hit_count = dst.hit_count;
    dst = std::move(r);
    save_rules_to_disk(priv->state->rules);
    refresh_rules_store(priv);
    gtk_label_set_text(priv->lbl_status, _("Updated Smart Rule."));
}

static void
on_rule_delete_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    if (priv->selected_rule_idx < 0 || priv->selected_rule_idx >= static_cast<gint>(priv->state->rules.size()))
        return;
    priv->state->rules.erase(priv->state->rules.begin() + priv->selected_rule_idx);
    priv->selected_rule_idx = -1;
    save_rules_to_disk(priv->state->rules);
    refresh_rules_store(priv);
    gtk_label_set_text(priv->lbl_status, _("Deleted Smart Rule."));
}

static void
on_load_starter_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    for (auto& sr : build_starter_rules())
    {
        bool dup = false;
        for (const auto& ex : priv->state->rules)
            if (ex.pattern == sr.pattern) { dup = true; break; }
        if (!dup)
            priv->state->rules.push_back(std::move(sr));
    }
    save_rules_to_disk(priv->state->rules);
    refresh_rules_store(priv);
    gtk_label_set_text(priv->lbl_status, _("Loaded starter Smart Rules."));
}

static void
on_test_rule_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    std::string sample = gtk_entry_get_text(priv->entry_test_payee);
    double amt = gtk_spin_button_get_value(priv->spin_test_amt);
    auto m = evaluate_rules(priv->state->rules, sample, "", amt);
    if (m.matched)
    {
        std::string msg = "Matched [" + m.rule_name + "]";
        if (!m.clean_payee.empty()) msg += "  →  Payee: \"" + m.clean_payee + "\"";
        if (!m.target_account.empty()) msg += "  →  Account: " + m.target_account;
        gtk_label_set_text(priv->lbl_test_result, msg.c_str());
    }
    else
    {
        gtk_label_set_text(priv->lbl_test_result, _("No Smart Rule matched (would fall through to Bayesian / Local Ollama)."));
    }
}

// --- Tab 2: 4-Tier Waterfall Queue & Local Ollama Batch Callbacks ---

static void
on_scan_uncategorized_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    priv->state->queue.clear();
    priv->state->book_accounts = collect_book_target_accounts();
    populate_account_combo(priv->combo_account, priv->state->book_accounts);

    QofBook* book = gnc_get_current_book();
    if (!book) return;
    Account* root = gnc_book_get_root_account(book);
    if (!root) return;

    int tier1_hits = 0;
    GList* all = gnc_account_get_descendants_sorted(root);
    for (GList* n = all; n; n = n->next)
    {
        Account* a = GNC_ACCOUNT(n->data);
        if (!a) continue;
        const char* aname = xaccAccountGetName(a);
        if (!aname) continue;
        std::string low(aname);
        for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (low.find("imbalance") == std::string::npos &&
            low.find("orphan") == std::string::npos &&
            low.find("uncategorized") == std::string::npos)
            continue;

        for (GList* sl = xaccAccountGetSplitList(a); sl; sl = sl->next)
        {
            Split* sp = GNC_SPLIT(sl->data);
            Transaction* tr = xaccSplitGetParent(sp);
            if (!tr) continue;
            double val = std::abs(gnc_numeric_to_double(xaccSplitGetValue(sp)));
            if (val < 0.01) continue;

            const char* desc = xaccTransGetDescription(tr);
            const char* memo = xaccSplitGetMemo(sp);
            time64 tpost = xaccTransGetDate(tr);
            GDateTime* dt = g_date_time_new_from_unix_local(static_cast<gint64>(tpost));
            gchar* dstr = dt ? g_date_time_format(dt, "%Y-%m-%d") : nullptr;
            if (dt) g_date_time_unref(dt);

            QueueRow row;
            row.trans = tr;
            row.imbalance_split = sp;
            row.date_str = dstr ? dstr : "";
            g_free(dstr);
            row.raw_payee = desc ? desc : "";
            row.memo = memo ? memo : "";
            row.amount = val;

            // Tier 1: Deterministic Smart Rules
            auto m = evaluate_rules(priv->state->rules, row.raw_payee, row.memo, row.amount);
            if (m.matched && (!m.target_account.empty() || !m.clean_payee.empty()))
            {
                row.apply = true;
                row.suggested_payee = m.clean_payee.empty() ? row.raw_payee : m.clean_payee;
                row.suggested_account = m.target_account;
                row.source_tier = "Tier 1: Smart Rule";
                row.confidence = 1.0;
                ++tier1_hits;
            }
            else
            {
                row.apply = false;
                row.source_tier = "Tier 4: Unmatched";
                row.confidence = 0.0;
            }
            priv->state->queue.push_back(std::move(row));
            if (priv->state->queue.size() >= 100)
                break;
        }
        if (priv->state->queue.size() >= 100)
            break;
    }
    g_list_free(all);

    refresh_queue_store(priv);
    char buf[200];
    std::snprintf(buf, sizeof(buf),
                  "Scanned %zu uncategorized/imbalance split(s): %d matched by Tier-1 Smart Rules, %zu ready for Local Ollama or manual review.",
                  priv->state->queue.size(), tier1_hits,
                  priv->state->queue.size() - static_cast<size_t>(tier1_hits));
    gtk_label_set_text(priv->lbl_ai_banner, buf);
}

static bool
looks_like_messy_bank_payee(const std::string& s)
{
    if (s.size() < 4) return false;
    int digits = 0;
    int upper = 0;
    int letters = 0;
    for (unsigned char c : s)
    {
        if (std::isdigit(c)) ++digits;
        if (std::isalpha(c))
        {
            ++letters;
            if (std::isupper(c)) ++upper;
        }
    }
    if (digits >= 3) return true;
    if (letters >= 6 && upper == letters) return true;
    if (s.find('*') != std::string::npos || s.find('#') != std::string::npos) return true;
    return false;
}

static void
on_scan_messy_payees_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    priv->state->queue.clear();
    priv->state->book_accounts = collect_book_target_accounts();
    populate_account_combo(priv->combo_account, priv->state->book_accounts);

    QofBook* book = gnc_get_current_book();
    if (!book) return;
    Account* root = gnc_book_get_root_account(book);
    if (!root) return;

    const time64 cutoff = static_cast<time64>(std::time(nullptr)) - static_cast<time64>(180) * 86400;
    int tier1_hits = 0;

    GList* all = gnc_account_get_descendants_sorted(root);
    for (GList* n = all; n; n = n->next)
    {
        Account* a = GNC_ACCOUNT(n->data);
        if (!a || xaccAccountGetPlaceholder(a)) continue;
        GNCAccountType t = xaccAccountGetType(a);
        if (t != ACCT_TYPE_EXPENSE) continue;

        gchar* cur_acct_fn = gnc_account_get_full_name(a);
        std::string cur_acct_str = cur_acct_fn ? cur_acct_fn : "";
        g_free(cur_acct_fn);

        for (GList* sl = xaccAccountGetSplitList(a); sl; sl = sl->next)
        {
            Split* sp = GNC_SPLIT(sl->data);
            Transaction* tr = xaccSplitGetParent(sp);
            if (!tr) continue;
            time64 tpost = xaccTransGetDate(tr);
            if (tpost < cutoff) continue;

            const char* desc = xaccTransGetDescription(tr);
            std::string raw_desc = desc ? desc : "";
            if (!looks_like_messy_bank_payee(raw_desc))
                continue;

            double val = std::abs(gnc_numeric_to_double(xaccSplitGetValue(sp)));
            if (val < 0.01) continue;

            const char* memo = xaccSplitGetMemo(sp);
            GDateTime* dt = g_date_time_new_from_unix_local(static_cast<gint64>(tpost));
            gchar* dstr = dt ? g_date_time_format(dt, "%Y-%m-%d") : nullptr;
            if (dt) g_date_time_unref(dt);

            QueueRow row;
            row.trans = tr;
            row.imbalance_split = sp;
            row.date_str = dstr ? dstr : "";
            g_free(dstr);
            row.raw_payee = raw_desc;
            row.memo = memo ? memo : "";
            row.amount = val;

            auto m = evaluate_rules(priv->state->rules, row.raw_payee, row.memo, row.amount);
            if (m.matched && !m.clean_payee.empty() && m.clean_payee != row.raw_payee)
            {
                row.apply = true;
                row.suggested_payee = m.clean_payee;
                row.suggested_account = m.target_account.empty() ? cur_acct_str : m.target_account;
                row.source_tier = "Tier 1: Smart Rule";
                row.confidence = 1.0;
                ++tier1_hits;
            }
            else
            {
                row.apply = false;
                row.suggested_account = cur_acct_str;
                row.source_tier = "Tier 4: Messy Payee";
                row.confidence = 0.0;
            }
            priv->state->queue.push_back(std::move(row));
            if (priv->state->queue.size() >= 60)
                break;
        }
        if (priv->state->queue.size() >= 60)
            break;
    }
    g_list_free(all);

    refresh_queue_store(priv);
    char buf[220];
    std::snprintf(buf, sizeof(buf),
                  "Scanned %zu recent messy bank payee(s) (last 180d): %d matched by Smart Rules, %zu ready for Local Ollama rename/cleanup.",
                  priv->state->queue.size(), tier1_hits,
                  priv->state->queue.size() - static_cast<size_t>(tier1_hits));
    gtk_label_set_text(priv->lbl_ai_banner, buf);
}

struct OllamaBatchCtx
{
    std::shared_ptr<bool> alive;
    GncPluginPageSmartRulesPrivate* priv = nullptr;
    SoupMessage* msg = nullptr;
    GCancellable* cancel = nullptr;
    double min_conf = 0.70;

    ~OllamaBatchCtx()
    {
        if (msg) g_object_unref(msg);
        if (cancel) g_object_unref(cancel);
    }
};

static void
on_ollama_batch_done(GObject* source, GAsyncResult* res, gpointer user_data)
{
    std::unique_ptr<OllamaBatchCtx> ctx(static_cast<OllamaBatchCtx*>(user_data));
    GError* err = nullptr;
    GBytes* bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), res, &err);

    if (!*ctx->alive || g_cancellable_is_cancelled(ctx->cancel) || !ctx->priv || !ctx->priv->root_widget)
    {
        if (bytes) g_bytes_unref(bytes);
        if (err) g_error_free(err);
        return;
    }

    auto* priv = ctx->priv;
    if (priv->btn_run_ollama)
        gtk_widget_set_sensitive(priv->btn_run_ollama, TRUE);

    // Tier 4: Silent graceful fallback when local AI is offline / timed out
    if (err || !bytes)
    {
        std::string reason = (err && err->message) ? err->message : "unreachable";
        if (err) g_error_free(err);
        if (bytes) g_bytes_unref(bytes);
        std::string msg = "Local AI offline (" + reason + ") — using Smart Rules + Bayesian matcher. Assign remaining rows manually or save as Smart Rules.";
        gtk_label_set_text(priv->lbl_ai_banner, msg.c_str());
        return;
    }

    const guint status = soup_message_get_status(ctx->msg);
    gsize len = 0;
    const auto* raw = static_cast<const char*>(g_bytes_get_data(bytes, &len));
    std::string body(raw ? raw : "", len);
    g_bytes_unref(bytes);

    if (status < 200 || status >= 300)
    {
        std::string msg = "Local AI unavailable (HTTP " + std::to_string(status) +
                          ") — falling back gracefully to Smart Rules only.";
        gtk_label_set_text(priv->lbl_ai_banner, msg.c_str());
        return;
    }

            auto suggestions = parse_ollama_categorize_response(body, priv->state->book_accounts);
            int applied_cnt = 0;
            for (const auto& s : suggestions)
            {
                if (s.id >= 0 && s.id < static_cast<int>(priv->state->queue.size()))
                {
                    auto& row = priv->state->queue[static_cast<size_t>(s.id)];
                    bool changed_payee = (!s.clean_payee.empty() && s.clean_payee != row.raw_payee);
                    if (!s.clean_payee.empty())
                        row.suggested_payee = s.clean_payee;
                    if (!s.account.empty())
                        row.suggested_account = s.account;
                    row.confidence = s.confidence;
                    row.source_tier = "Tier 3: Local Ollama";
                    row.apply = ((changed_payee || !s.account.empty()) && s.confidence >= ctx->min_conf);
                    ++applied_cnt;
                }
            }
            refresh_queue_store(priv);

            if (applied_cnt == 0)
            {
                std::string snip = body.substr(0, std::min<size_t>(body.size(), 180));
                for (char& ch : snip)
                    if (ch == '
    ' || ch == '
    ') ch = ' ';
                std::string msg = "Local Ollama returned 0 usable suggestions. Raw preview: " + snip;
                gtk_label_set_text(priv->lbl_ai_banner, msg.c_str());
            }
            else
            {
                char msg[192];
                std::snprintf(msg, sizeof(msg),
                              "Local Ollama returned %d suggestion(s). Review and click 'Apply Checked to Book' or 'Promote Row to Smart Rule'.",
                              applied_cnt);
                gtk_label_set_text(priv->lbl_ai_banner, msg);
            }

}

static void
on_run_ollama_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    save_ai_prefs(priv);

    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(priv->chk_enable_ollama)))
    {
        gtk_label_set_text(priv->lbl_ai_banner,
                           _("Local Ollama categorizer is disabled — using Tier 1 Smart Rules only."));
        return;
    }

    std::vector<AiCatItem> batch;
    for (size_t i = 0; i < priv->state->queue.size() && batch.size() < 15; ++i)

    {
        const auto& q = priv->state->queue[i];
        if (q.source_tier.find("Tier 1") != std::string::npos)
            continue;
        batch.push_back({static_cast<int>(i), q.raw_payee, q.memo, q.amount});
    }
    if (batch.empty())
    {
        gtk_label_set_text(priv->lbl_ai_banner, _("No unmatched transactions in queue — click 'Scan Uncategorized' first."));
        return;
    }

    std::string endpoint = gtk_entry_get_text(priv->entry_ollama_url);
    while (!endpoint.empty() && endpoint.back() == '/') endpoint.pop_back();
    if (endpoint.find("/api/chat") == std::string::npos)
        endpoint += "/api/chat";
    std::string model = gtk_entry_get_text(priv->entry_ollama_model);
    if (model.empty()) model = "qwen3:8b";

    int timeout_sec = gtk_spin_button_get_value_as_int(priv->spin_timeout_sec);
    soup_session_set_timeout(priv->state->soup, static_cast<guint>(std::clamp(timeout_sec, 2, 120)));


    if (priv->state->ai_cancel)
    {
        g_cancellable_cancel(priv->state->ai_cancel);
        g_object_unref(priv->state->ai_cancel);
    }
    priv->state->ai_cancel = g_cancellable_new();

    SoupMessage* msg = soup_message_new("POST", endpoint.c_str());
    if (!msg)
    {
        gtk_label_set_text(priv->lbl_ai_banner, _("Invalid Ollama URL — falling back to Smart Rules only."));
        return;
    }

    std::string payload = build_ollama_categorize_request(model, batch, priv->state->book_accounts);
    GBytes* body = g_bytes_new(payload.data(), payload.size());
    soup_message_set_request_body_from_bytes(msg, "application/json", body);
    g_bytes_unref(body);

    auto* ctx = new OllamaBatchCtx();
    ctx->alive = priv->state->alive;
    ctx->priv = priv;
    ctx->msg = msg; // transfers ownership
    ctx->cancel = G_CANCELLABLE(g_object_ref(priv->state->ai_cancel));
    ctx->min_conf = gtk_spin_button_get_value(priv->spin_min_conf);

    if (priv->btn_run_ollama)
        gtk_widget_set_sensitive(priv->btn_run_ollama, FALSE);
    gtk_label_set_text(priv->lbl_ai_banner, _("Querying local Ollama (non-blocking, structured JSON)..."));

    soup_session_send_and_read_async(
        priv->state->soup, msg, G_PRIORITY_DEFAULT, priv->state->ai_cancel, on_ollama_batch_done, ctx);
}

static void
on_queue_toggled(GtkCellRendererToggle*, gchar* path_str, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    GtkTreePath* path = gtk_tree_path_new_from_string(path_str);
    GtkTreeIter it;
    if (gtk_tree_model_get_iter(GTK_TREE_MODEL(priv->queue_store), &it, path))
    {
        gint idx = -1;
        gtk_tree_model_get(GTK_TREE_MODEL(priv->queue_store), &it, 0, &idx, -1);
        if (idx >= 0 && idx < static_cast<gint>(priv->state->queue.size()))
        {
            priv->state->queue[static_cast<size_t>(idx)].apply =
                !priv->state->queue[static_cast<size_t>(idx)].apply;
            refresh_queue_store(priv);
        }
    }
    gtk_tree_path_free(path);
}

static void
on_apply_queue_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    QofBook* book = gnc_get_current_book();
    if (!book) return;
    Account* root = gnc_book_get_root_account(book);
    if (!root) return;

    int updated = 0;
    gnc_suspend_gui_refresh();
    for (auto& q : priv->state->queue)
    {
        if (!q.apply || !q.trans || !q.imbalance_split)
            continue;
        Account* dest = q.suggested_account.empty()
            ? nullptr
            : gnc_account_lookup_by_full_name(root, q.suggested_account.c_str());
        if (!dest && q.suggested_payee.empty())
            continue;

        xaccTransBeginEdit(q.trans);
        if (!q.suggested_payee.empty())
            xaccTransSetDescription(q.trans, q.suggested_payee.c_str());
        if (dest)
            xaccSplitSetAccount(q.imbalance_split, dest);
        xaccTransCommitEdit(q.trans);
        q.apply = false;
        ++updated;
    }
    gnc_resume_gui_refresh();

    if (updated > 0)
        on_scan_uncategorized_clicked(nullptr, priv);

    char buf[128];
    std::snprintf(buf, sizeof(buf), "Applied %d categorized transaction(s) to your GnuCash book.", updated);
    gtk_label_set_text(priv->lbl_status, buf);
}

static void
on_promote_to_rule_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    GtkTreeSelection* sel = gtk_tree_view_get_selection(priv->queue_tv);
    GtkTreeModel* m = nullptr;
    GtkTreeIter it;
    if (!gtk_tree_selection_get_selected(sel, &m, &it))
        return;

    gint idx = -1;
    gtk_tree_model_get(m, &it, 0, &idx, -1);
    if (idx < 0 || idx >= static_cast<gint>(priv->state->queue.size()))
        return;

    const auto& q = priv->state->queue[static_cast<size_t>(idx)];
    SmartRule r;
    r.id = "rule_" + std::to_string(static_cast<long long>(std::time(nullptr)));
    r.enabled = true;
    r.priority = 50;
    r.name = q.suggested_payee.empty() ? q.raw_payee : q.suggested_payee;
    r.pattern = q.raw_payee;
    r.rename_payee = q.suggested_payee;
    r.target_account = q.suggested_account;
    priv->state->rules.push_back(std::move(r));
    save_rules_to_disk(priv->state->rules);
    refresh_rules_store(priv);
    gtk_label_set_text(priv->lbl_status, _("Promoted selected row to permanent Tier-1 Smart Rule."));
}

} // anonymous namespace

static void gnc_plugin_page_smart_rules_finalize(GObject* object);
static GtkWidget* gnc_plugin_page_smart_rules_create_widget(GncPluginPage* plugin_page);
static void gnc_plugin_page_smart_rules_destroy_widget(GncPluginPage* plugin_page);
static void gnc_plugin_page_smart_rules_save_page(GncPluginPage* plugin_page, GKeyFile* key_file, const gchar* group_name);
static GncPluginPage* gnc_plugin_page_smart_rules_recreate_page(GtkWidget* window, GKeyFile* key_file, const gchar* group_name);

G_DEFINE_TYPE_WITH_PRIVATE(GncPluginPageSmartRules, gnc_plugin_page_smart_rules, GNC_TYPE_PLUGIN_PAGE)

#define GNC_PLUGIN_PAGE_SMART_RULES_GET_PRIVATE(o) \
    ((GncPluginPageSmartRulesPrivate*)gnc_plugin_page_smart_rules_get_instance_private((GncPluginPageSmartRules*)(o)))

static void
show_smart_rules_help_dialog(GtkWindow* parent)
{
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        _("Smart Rules & Local AI Categorizer — Help"), parent,
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        _("_Close"), GTK_RESPONSE_CLOSE, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 800, 560);

    GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget* nb = gtk_notebook_new();
    gtk_container_set_border_width(GTK_CONTAINER(nb), 8);
    gtk_box_pack_start(GTK_BOX(content), nb, TRUE, TRUE, 0);

    auto add_help_tab = [&](const char* tab_title, const char* body_text) {
        GtkWidget* tv = gtk_text_view_new();
        gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
        gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(tv), FALSE);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_left_margin(GTK_TEXT_VIEW(tv), 12);
        gtk_text_view_set_right_margin(GTK_TEXT_VIEW(tv), 12);
        gtk_text_view_set_top_margin(GTK_TEXT_VIEW(tv), 10);
        gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(tv), 10);

        GtkTextBuffer* buf = gtk_text_buffer_new(nullptr);
        gtk_text_buffer_set_text(buf, body_text, -1);
        gtk_text_view_set_buffer(GTK_TEXT_VIEW(tv), buf);
        g_object_unref(buf);

        GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                       GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
        gtk_container_add(GTK_CONTAINER(scroll), tv);
        gtk_notebook_append_page(GTK_NOTEBOOK(nb), scroll, gtk_label_new(tab_title));
    };

    add_help_tab(_("Smart Rules Manager"),
        "SMART RULES ENGINE (TIER 1 — AUTOMATIC ON QFX/OFX IMPORT)\n"
        "============================================================\n\n"
        "HOW SMART RULES WORK\n"
        "  • Enabled rules run automatically during every OFX/QFX bank import,\n"
        "    evaluated in ascending Priority order (lower number = higher priority).\n"
        "  • Match Modes: Choose case-insensitive 'Contains' (e.g. publix) or\n"
        "    ECMAScript 'Regex' (e.g. amzn|amazon or sam'?s\\s*club).\n"
        "  • Amount Bounds: Optional Min $ and Max $ let you route the same\n"
        "    merchant differently by price (e.g. Amazon $14–$16 -> Subscriptions\n"
        "    vs. larger Amazon orders -> Shopping).\n"
        "  • Actions: Automatically rewrite cryptic bank descriptions into a\n"
        "    Clean Payee, apply a Memo Override, and assign a Target Account.\n\n"
        "TESTING & STORAGE\n"
        "  • Use the Live Tester bar at the bottom to test any raw bank string\n"
        "    and amount against your active rules before importing.\n"
        "  • Rules are saved locally with 0600 permissions in:\n"
        "    ~/.local/share/gnucash/smart-rules.json\n"
        "  • Press F1 anytime while on this tab to reopen this Help window.\n");

    add_help_tab(_("Local Ollama & 4-Tier Fallback"),
        "OPTIONAL LOCAL OLLAMA CATEGORIZER (4-TIER WATERFALL)\n"
        "============================================================\n\n"
        "4-TIER WATERFALL\n"
        "  1. Tier 1 — Smart Rules (instant, 100% offline)\n"
        "  2. Tier 2 — GnuCash Bayesian Matcher (instant, 100% offline)\n"
        "  3. Tier 3 — Local Ollama Batch Pass (optional, private LAN)\n"
        "  4. Tier 4 — Silent Graceful Fallback: If Ollama is stopped, offline,\n"
        "     or times out, no blocking errors appear—unmatched rows stay ready\n"
        "     for manual assignment.\n\n"
        "RECOMMENDED LOCAL MODELS & PRIVACY\n"
        "  • Recommended: qwen3:8b (best 8 GB VRAM balance) or gemma4:e2b /\n"
        "    llama3.2:3b (fastest on CPU). Avoid reasoning models like deepseek-r1.\n"
        "  • Uses Ollama Structured Outputs (`format` JSON schema, temperature 0)\n"
        "    and strictly filters out any account not present in your GnuCash book.\n"
        "  • Click 'Promote Row to Smart Rule' on any categorized row to turn it\n"
        "    into a permanent Tier-1 rule so future imports work without AI.\n");

    gtk_widget_show_all(dlg);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

static void
on_smart_rules_help_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageSmartRulesPrivate*>(user_data);
    GtkWidget* top = (priv && priv->root_widget) ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    show_smart_rules_help_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
}

static void
on_smart_rules_f1_help(GncPluginPage* page)
{
    auto* priv = GNC_PLUGIN_PAGE_SMART_RULES_GET_PRIVATE(GNC_PLUGIN_PAGE_SMART_RULES(page));
    GtkWidget* top = (priv && priv->root_widget) ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    show_smart_rules_help_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
}

static void
gnc_plugin_page_smart_rules_class_init(GncPluginPageSmartRulesClass* klass)
{
    GObjectClass* object_class = G_OBJECT_CLASS(klass);
    GncPluginPageClass* gnc_plugin_class = GNC_PLUGIN_PAGE_CLASS(klass);

    object_class->finalize = gnc_plugin_page_smart_rules_finalize;

    gnc_plugin_class->tab_icon = GNC_ICON_ACCOUNT;
    gnc_plugin_class->plugin_name = GNC_PLUGIN_PAGE_SMART_RULES_NAME;
    gnc_plugin_class->create_widget = gnc_plugin_page_smart_rules_create_widget;
    gnc_plugin_class->destroy_widget = gnc_plugin_page_smart_rules_destroy_widget;
    gnc_plugin_class->save_page = gnc_plugin_page_smart_rules_save_page;
    gnc_plugin_class->recreate_page = gnc_plugin_page_smart_rules_recreate_page;
}

static void
gnc_plugin_page_smart_rules_init(GncPluginPageSmartRules* page)
{
    auto* priv = GNC_PLUGIN_PAGE_SMART_RULES_GET_PRIVATE(page);
    priv->owner_page = page;
    priv->state = new SmartRulesPageState();
    gnc_plugin_page_add_book(GNC_PLUGIN_PAGE(page), gnc_get_current_book());
}

static void
gnc_plugin_page_smart_rules_finalize(GObject* object)
{
    g_return_if_fail(GNC_IS_PLUGIN_PAGE_SMART_RULES(object));
    auto* page = GNC_PLUGIN_PAGE_SMART_RULES(object);
    auto* priv = GNC_PLUGIN_PAGE_SMART_RULES_GET_PRIVATE(page);
    delete priv->state;
    priv->state = nullptr;
    G_OBJECT_CLASS(gnc_plugin_page_smart_rules_parent_class)->finalize(object);
}

static GtkWidget*
gnc_plugin_page_smart_rules_create_widget(GncPluginPage* plugin_page)
{
    auto* page = GNC_PLUGIN_PAGE_SMART_RULES(plugin_page);
    auto* priv = GNC_PLUGIN_PAGE_SMART_RULES_GET_PRIVATE(page);
    if (priv->root_widget)
        return priv->root_widget;

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(root), 8);
    priv->root_widget = root;

    // Header bar
    GtkWidget* hbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* title = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(title), _("<b>Smart Rules Engine &amp; Local AI Categorizer</b>"));
    gtk_box_pack_start(GTK_BOX(hbar), title, FALSE, FALSE, 4);

    GtkWidget* btn_help = gtk_button_new_with_label(_("Help (F1)"));
    g_signal_connect(btn_help, "clicked", G_CALLBACK(on_smart_rules_help_clicked), priv);
    gtk_box_pack_end(GTK_BOX(hbar), btn_help, FALSE, FALSE, 0);

    priv->lbl_status = GTK_LABEL(gtk_label_new(_("Tier 1 Smart Rules run automatically on every QFX/OFX import.")));
    gtk_label_set_xalign(priv->lbl_status, 1.0f);
    gtk_box_pack_end(GTK_BOX(hbar), GTK_WIDGET(priv->lbl_status), TRUE, TRUE, 4);

    gtk_box_pack_start(GTK_BOX(root), hbar, FALSE, FALSE, 0);

    GtkWidget* nb = gtk_notebook_new();
    gtk_box_pack_start(GTK_BOX(root), nb, TRUE, TRUE, 0);

    // =========================================================================
    // Tab 1: Smart Rules Manager
    // =========================================================================
    GtkWidget* tab_rules = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_rules), 8);

    priv->rules_store = gtk_list_store_new(10, G_TYPE_INT, G_TYPE_BOOLEAN, G_TYPE_INT,
                                           G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                           G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT);
    priv->rules_tv = GTK_TREE_VIEW(gtk_tree_view_new_with_model(GTK_TREE_MODEL(priv->rules_store)));
    GtkCellRenderer* tog = gtk_cell_renderer_toggle_new();
    g_signal_connect(tog, "toggled", G_CALLBACK(on_rule_toggled), priv);
    gtk_tree_view_append_column(priv->rules_tv,
        gtk_tree_view_column_new_with_attributes(_("On"), tog, "active", 1, nullptr));

    const char* r_titles[] = {"Prio", "Rule Name", "Match Pattern", "Mode", "Amount", "Clean Payee", "Target Account", "Hits"};
    const int r_cols[] = {2, 3, 4, 5, 6, 7, 8, 9};
    for (int i = 0; i < 8; ++i)
    {
        GtkCellRenderer* r = gtk_cell_renderer_text_new();
        GtkTreeViewColumn* c = gtk_tree_view_column_new_with_attributes(r_titles[i], r, "text", r_cols[i], nullptr);
        if (r_cols[i] == 4 || r_cols[i] == 8) gtk_tree_view_column_set_expand(c, TRUE);
        gtk_tree_view_column_set_resizable(c, TRUE);
        gtk_tree_view_column_set_sort_column_id(c, r_cols[i]);
        gtk_tree_view_append_column(priv->rules_tv, c);
    }
    g_signal_connect(gtk_tree_view_get_selection(priv->rules_tv), "changed", G_CALLBACK(on_rule_sel_changed), priv);

    GtkWidget* rsw = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(rsw), 170);
    gtk_container_add(GTK_CONTAINER(rsw), GTK_WIDGET(priv->rules_tv));
    gtk_box_pack_start(GTK_BOX(tab_rules), rsw, TRUE, TRUE, 0);

    // Rule Editor
    GtkWidget* ed_frame = gtk_frame_new(_("Rule Editor"));
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 6);

    priv->entry_name = GTK_ENTRY(gtk_entry_new());
    priv->entry_pattern = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(priv->entry_pattern, _("e.g. publix or amzn|amazon"));
    gtk_widget_set_hexpand(GTK_WIDGET(priv->entry_pattern), TRUE);
    priv->chk_regex = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Regex")));
    priv->chk_match_memo = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Also Match Memo")));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_match_memo), TRUE);
    priv->spin_priority = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(1, 999, 10));
    gtk_spin_button_set_value(priv->spin_priority, 100);
    priv->spin_min_amt = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0.0, 1000000.0, 10.0));
    priv->spin_max_amt = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0.0, 1000000.0, 10.0));
    priv->entry_rename = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(priv->entry_rename, _("Optional clean payee name"));
    priv->combo_account = GTK_COMBO_BOX_TEXT(gtk_combo_box_text_new());
    gtk_widget_set_hexpand(GTK_WIDGET(priv->combo_account), TRUE);
    priv->entry_memo = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(priv->entry_memo, _("Optional memo override"));

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(_("Name")), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(priv->entry_name), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(_("Pattern")), 2, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(priv->entry_pattern), 3, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(priv->chk_regex), 4, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(priv->chk_match_memo), 5, 0, 1, 1);

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(_("Priority")), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(priv->spin_priority), 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(_("Min $ (0=any)")), 2, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(priv->spin_min_amt), 3, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(_("Max $ (0=any)")), 4, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(priv->spin_max_amt), 5, 1, 1, 1);

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(_("Clean Payee")), 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(priv->entry_rename), 1, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(_("Target Account")), 2, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(priv->combo_account), 3, 2, 3, 1);

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(_("Memo Override")), 0, 3, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(priv->entry_memo), 1, 3, 2, 1);

    GtkWidget* rbtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* b_add = gtk_button_new_with_label(_("Add Rule"));
    GtkWidget* b_upd = gtk_button_new_with_label(_("Update Selected"));
    GtkWidget* b_del = gtk_button_new_with_label(_("Delete"));
    GtkWidget* b_st = gtk_button_new_with_label(_("Load Starter Rules"));
    g_signal_connect(b_add, "clicked", G_CALLBACK(on_rule_add_clicked), priv);
    g_signal_connect(b_upd, "clicked", G_CALLBACK(on_rule_update_clicked), priv);
    g_signal_connect(b_del, "clicked", G_CALLBACK(on_rule_delete_clicked), priv);
    g_signal_connect(b_st, "clicked", G_CALLBACK(on_load_starter_clicked), priv);
    gtk_box_pack_start(GTK_BOX(rbtns), b_add, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(rbtns), b_upd, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(rbtns), b_del, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(rbtns), b_st, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(grid), rbtns, 3, 3, 3, 1);

    gtk_container_add(GTK_CONTAINER(ed_frame), grid);
    gtk_box_pack_start(GTK_BOX(tab_rules), ed_frame, FALSE, FALSE, 0);

    // Live Rule Tester
    GtkWidget* tbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    priv->entry_test_payee = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(priv->entry_test_payee, _("Test raw bank string (e.g. POS DEBIT-DC 3355 PUBLIX #412)..."));
    gtk_widget_set_hexpand(GTK_WIDGET(priv->entry_test_payee), TRUE);
    priv->spin_test_amt = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0.0, 100000.0, 10.0));
    gtk_spin_button_set_value(priv->spin_test_amt, 50.0);
    GtkWidget* b_test = gtk_button_new_with_label(_("Test Rules"));
    g_signal_connect(b_test, "clicked", G_CALLBACK(on_test_rule_clicked), priv);
    gtk_box_pack_start(GTK_BOX(tbox), gtk_label_new(_("Tester:")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tbox), GTK_WIDGET(priv->entry_test_payee), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(tbox), GTK_WIDGET(priv->spin_test_amt), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tbox), b_test, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab_rules), tbox, FALSE, FALSE, 0);

    priv->lbl_test_result = GTK_LABEL(gtk_label_new(""));
    gtk_widget_set_halign(GTK_WIDGET(priv->lbl_test_result), GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(tab_rules), GTK_WIDGET(priv->lbl_test_result), FALSE, FALSE, 0);

    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_rules, gtk_label_new(_("1. Smart Rules Manager")));

    // =========================================================================
    // Tab 2: Local Ollama Categorizer & Uncategorized Queue
    // =========================================================================
    GtkWidget* tab_ai = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_ai), 8);

    GtkWidget* agrid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(agrid), 4);
    gtk_grid_set_column_spacing(GTK_GRID(agrid), 8);

    priv->chk_enable_ollama = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Enable Optional Local Ollama Categorizer (Private LAN Only)")));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(priv->chk_enable_ollama), TRUE);
    priv->entry_ollama_url = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_text(priv->entry_ollama_url, "http://localhost:11434");
    gtk_widget_set_hexpand(GTK_WIDGET(priv->entry_ollama_url), TRUE);

    priv->combo_ollama_model = GTK_COMBO_BOX_TEXT(gtk_combo_box_text_new_with_entry());
    priv->entry_ollama_model = GTK_ENTRY(gtk_bin_get_child(GTK_BIN(priv->combo_ollama_model)));
    for (const char* m : {"qwen3:8b", "qwen3.5:9b", "gemma4:e2b", "gemma4:e4b", "llama3.2:3b", "gemma4:12b"})
        gtk_combo_box_text_append_text(priv->combo_ollama_model, m);
    gtk_entry_set_text(priv->entry_ollama_model, "qwen3:8b");

    priv->spin_timeout_sec = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(2, 120, 5));
    gtk_spin_button_set_value(priv->spin_timeout_sec, 30);

    priv->spin_min_conf = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0.10, 1.00, 0.05));
    gtk_spin_button_set_digits(priv->spin_min_conf, 2);
    gtk_spin_button_set_value(priv->spin_min_conf, 0.70);

    gtk_grid_attach(GTK_GRID(agrid), GTK_WIDGET(priv->chk_enable_ollama), 0, 0, 6, 1);
    gtk_grid_attach(GTK_GRID(agrid), gtk_label_new(_("Ollama URL")), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(agrid), GTK_WIDGET(priv->entry_ollama_url), 1, 1, 2, 1);
    gtk_grid_attach(GTK_GRID(agrid), gtk_label_new(_("Model")), 3, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(agrid), GTK_WIDGET(priv->combo_ollama_model), 4, 1, 2, 1);
    gtk_grid_attach(GTK_GRID(agrid), gtk_label_new(_("Timeout (sec)")), 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(agrid), GTK_WIDGET(priv->spin_timeout_sec), 1, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(agrid), gtk_label_new(_("Auto-Check Confidence")), 2, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(agrid), GTK_WIDGET(priv->spin_min_conf), 3, 2, 1, 1);

    gtk_box_pack_start(GTK_BOX(tab_ai), agrid, FALSE, FALSE, 0);

    GtkWidget* qbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* b_scan = gtk_button_new_with_label(_("Scan Uncategorized"));
    GtkWidget* b_messy = gtk_button_new_with_label(_("Scan Messy Payees (180d)"));
    g_signal_connect(b_messy, "clicked", G_CALLBACK(on_scan_messy_payees_clicked), priv);
    priv->btn_run_ollama = gtk_button_new_with_label(_("Ask Local Ollama (Batch)"));

    gtk_style_context_add_class(gtk_widget_get_style_context(priv->btn_run_ollama), "suggested-action");
    GtkWidget* b_apply = gtk_button_new_with_label(_("Apply Checked to Book"));
    GtkWidget* b_prom = gtk_button_new_with_label(_("Promote Row to Smart Rule"));
    g_signal_connect(b_scan, "clicked", G_CALLBACK(on_scan_uncategorized_clicked), priv);
    g_signal_connect(priv->btn_run_ollama, "clicked", G_CALLBACK(on_run_ollama_clicked), priv);
    g_signal_connect(b_apply, "clicked", G_CALLBACK(on_apply_queue_clicked), priv);
    g_signal_connect(b_prom, "clicked", G_CALLBACK(on_promote_to_rule_clicked), priv);
    gtk_box_pack_start(GTK_BOX(qbar), b_scan, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(qbar), b_messy, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(qbar), priv->btn_run_ollama, FALSE, FALSE, 0);

    gtk_box_pack_end(GTK_BOX(qbar), b_apply, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(qbar), b_prom, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab_ai), qbar, FALSE, FALSE, 2);

    priv->lbl_ai_banner = GTK_LABEL(gtk_label_new(_("4-Tier Waterfall: Smart Rules → Bayesian → Optional Local Ollama → Silent Manual Fallback.")));
    gtk_widget_set_halign(GTK_WIDGET(priv->lbl_ai_banner), GTK_ALIGN_START);
    gtk_label_set_line_wrap(priv->lbl_ai_banner, TRUE);
    gtk_box_pack_start(GTK_BOX(tab_ai), GTK_WIDGET(priv->lbl_ai_banner), FALSE, FALSE, 2);

    priv->queue_store = gtk_list_store_new(10, G_TYPE_INT, G_TYPE_BOOLEAN, G_TYPE_STRING,
                                           G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                           G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    priv->queue_tv = GTK_TREE_VIEW(gtk_tree_view_new_with_model(GTK_TREE_MODEL(priv->queue_store)));
    GtkCellRenderer* qtog = gtk_cell_renderer_toggle_new();
    g_signal_connect(qtog, "toggled", G_CALLBACK(on_queue_toggled), priv);
    gtk_tree_view_append_column(priv->queue_tv,
        gtk_tree_view_column_new_with_attributes(_("Apply"), qtog, "active", 1, nullptr));

    const char* q_titles[] = {"Date", "Raw Bank Payee", "Amount", "Clean Payee", "Suggested Account", "Source", "Conf"};
    const int q_cols[] = {2, 3, 4, 5, 6, 7, 8};
    for (int i = 0; i < 7; ++i)
    {
        GtkCellRenderer* r = gtk_cell_renderer_text_new();
        if (q_cols[i] == 4 || q_cols[i] == 8) g_object_set(r, "xalign", 1.0f, nullptr);
        GtkTreeViewColumn* c = (q_cols[i] == 7)
            ? gtk_tree_view_column_new_with_attributes(q_titles[i], r, "text", q_cols[i], "foreground", 9, nullptr)
            : gtk_tree_view_column_new_with_attributes(q_titles[i], r, "text", q_cols[i], nullptr);
        if (q_cols[i] == 3 || q_cols[i] == 6) gtk_tree_view_column_set_expand(c, TRUE);
        gtk_tree_view_column_set_resizable(c, TRUE);
        gtk_tree_view_append_column(priv->queue_tv, c);
    }
    GtkWidget* qsw = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(qsw), GTK_WIDGET(priv->queue_tv));
    gtk_box_pack_start(GTK_BOX(tab_ai), qsw, TRUE, TRUE, 0);

    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_ai, gtk_label_new(_("2. Local Ollama Categorizer")));

    priv->state->book_accounts = collect_book_target_accounts();
    populate_account_combo(priv->combo_account, priv->state->book_accounts);
    load_rules_from_disk(priv->state->rules);
    load_ai_prefs(priv);
    refresh_rules_store(priv);

    g_object_set_data(G_OBJECT(plugin_page), "gnc-page-help-fn",
                      reinterpret_cast<gpointer>(on_smart_rules_f1_help));
    gtk_widget_show_all(root);

    return root;
}

static void
gnc_plugin_page_smart_rules_save_page(GncPluginPage* plugin_page, GKeyFile*, const gchar*)
{
    auto* page = GNC_PLUGIN_PAGE_SMART_RULES(plugin_page);
    auto* priv = GNC_PLUGIN_PAGE_SMART_RULES_GET_PRIVATE(page);
    save_ai_prefs(priv);
}

static GncPluginPage*
gnc_plugin_page_smart_rules_recreate_page(GtkWidget*, GKeyFile*, const gchar*)
{
    return gnc_plugin_page_smart_rules_new();
}

static void
gnc_plugin_page_smart_rules_destroy_widget(GncPluginPage* plugin_page)
{
    auto* page = GNC_PLUGIN_PAGE_SMART_RULES(plugin_page);
    auto* priv = GNC_PLUGIN_PAGE_SMART_RULES_GET_PRIVATE(page);
    if (priv->root_widget)
    {
        save_ai_prefs(priv);
        if (priv->state && priv->state->ai_cancel)
            g_cancellable_cancel(priv->state->ai_cancel);
        if (priv->rules_store) g_object_unref(priv->rules_store);
        if (priv->queue_store) g_object_unref(priv->queue_store);
        priv->rules_store = nullptr;
        priv->queue_store = nullptr;
        priv->root_widget = nullptr;
    }
}

extern "C" GncPluginPage*
gnc_plugin_page_smart_rules_new(void)
{
    auto* page = GNC_PLUGIN_PAGE_SMART_RULES(g_object_new(GNC_TYPE_PLUGIN_PAGE_SMART_RULES, nullptr));
    g_object_set(G_OBJECT(page), "page-name", _("Smart Rules & AI"), nullptr);
    return GNC_PLUGIN_PAGE(page);
}

extern "C" gchar*
gnc_smart_rules_apply_to_import(const gchar* raw_payee,
                                const gchar* raw_memo,
                                double abs_amount,
                                gchar** out_clean_payee,
                                gchar** out_memo_override)
{
    if (out_clean_payee) *out_clean_payee = nullptr;
    if (out_memo_override) *out_memo_override = nullptr;

    std::vector<SmartRule> rules;
    if (!load_rules_from_disk(rules) || rules.empty())
        return nullptr;

    auto m = evaluate_rules(rules, raw_payee ? raw_payee : "", raw_memo ? raw_memo : "", abs_amount);
    if (!m.matched)
        return nullptr;

    if (m.rule_index >= 0 && m.rule_index < static_cast<int>(rules.size()))
    {
        ++rules[static_cast<size_t>(m.rule_index)].hit_count;
        save_rules_to_disk(rules);
    }

    if (out_clean_payee && !m.clean_payee.empty())
        *out_clean_payee = g_strdup(m.clean_payee.c_str());
    if (out_memo_override && !m.memo_override.empty())
        *out_memo_override = g_strdup(m.memo_override.c_str());
    return m.target_account.empty() ? nullptr : g_strdup(m.target_account.c_str());
}
