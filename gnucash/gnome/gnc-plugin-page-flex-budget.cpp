/********************************************************************
 * gnc-plugin-page-flex-budget.cpp -- Flex, Fixed & Rollover        *
 * Budgeting page for GnuCash.                                      *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#include <config.h>

#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <cairo.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <string>
#include <unordered_set>
#include <vector>

#include "Account.h"
#include "Split.h"
#include "Transaction.h"
#include "gnc-filepath-utils.h"
#include "gnc-flex-budget-engine.hpp"
#include "gnc-icons.h"
#include "gnc-main-window.h"
#include "gnc-plugin-page-flex-budget.h"
#include "gnc-session.h"
#include "gnc-ui-util.h"

using namespace gnc::budget;

namespace {

std::string fmt_grouped_money(double v)
{
    long long iv = std::llround(v);
    unsigned long long uv = (iv < 0)
        ? static_cast<unsigned long long>(-(iv + 1)) + 1ULL
        : static_cast<unsigned long long>(iv);
    std::string raw = std::to_string(uv);
    std::string out;
    out.reserve(raw.size() + raw.size() / 3 + 2);
    int cnt = 0;
    for (auto it = raw.rbegin(); it != raw.rend(); ++it)
    {
        if (cnt > 0 && cnt % 3 == 0)
            out.push_back(',');
        out.push_back(*it);
        ++cnt;
    }
    std::reverse(out.begin(), out.end());
    return (iv < 0 ? "-$" : "$") + out;
}

std::string fmt_signed_money(double v)
{
    if (v > 0.5)
        return "+" + fmt_grouped_money(v);
    return fmt_grouped_money(v);
}

struct FlexBudgetPageState
{
    int target_year = 2026;
    int target_month = 12;
    std::vector<BudgetCategoryRule> rules;
    std::vector<BudgetLedgerTxn> txns;
    FlexBudgetSummary summary;
};

struct GncPluginPageFlexBudgetPrivate
{
    GncPluginPageFlexBudget* owner_page = nullptr;
    GtkWidget* root_widget = nullptr;

    GtkLabel* lbl_month = nullptr;

    // 5 KPI Cards
    GtkLabel* lbl_kpi_flex = nullptr;
    GtkLabel* lbl_kpi_fixed = nullptr;
    GtkLabel* lbl_kpi_rollover = nullptr;
    GtkLabel* lbl_kpi_unbudgeted = nullptr;
    GtkLabel* lbl_kpi_cashflow = nullptr;

    // Tab 1: Overview & Flex Pool
    GtkDrawingArea* pool_area = nullptr;
    GtkTreeView* cat_view = nullptr;
    GtkListStore* cat_store = nullptr;

    // Tab 2: Rollover Sinking Funds
    GtkLabel* lbl_rollover_summary = nullptr;
    GtkListStore* rollover_store = nullptr;

    // Tab 3: Unbudgeted Expenses
    GtkTreeView* unbud_view = nullptr;
    GtkListStore* unbud_store = nullptr;

    FlexBudgetPageState* state = nullptr;
};

static GtkWidget*
make_kpi_card(const char* title, GtkLabel** out_val_lbl)
{
    GtkWidget* frame = gtk_frame_new(nullptr);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_container_set_border_width(GTK_CONTAINER(box), 8);
    gtk_container_add(GTK_CONTAINER(frame), box);

    GtkWidget* t = gtk_label_new(title);
    gtk_widget_set_halign(t, GTK_ALIGN_START);
    gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(t), "gnc-class-lighter-grey-mix");

    GtkWidget* v = gtk_label_new("—");
    gtk_widget_set_halign(v, GTK_ALIGN_START);
    gtk_label_set_ellipsize(GTK_LABEL(v), PANGO_ELLIPSIZE_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(v), "gnc-class-strong");

    gtk_box_pack_start(GTK_BOX(box), t, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), v, FALSE, FALSE, 0);
    if (out_val_lbl)
        *out_val_lbl = GTK_LABEL(v);
    return frame;
}

static void
load_rules_from_disk(FlexBudgetPageState* st)
{
    if (!st) return;
    gchar* path = gnc_build_userdata_path("flex-budget.json");
    if (!path) return;
    gchar* contents = nullptr;
    gsize len = 0;
    if (g_file_get_contents(path, &contents, &len, nullptr) && contents)
    {
        st->rules = deserialize_rules_json(std::string(contents, len));
        g_free(contents);
    }
    g_free(path);
}

static void
save_rules_to_disk(const FlexBudgetPageState* st)
{
    if (!st) return;
    gchar* path = gnc_build_userdata_path("flex-budget.json");
    if (!path) return;
    std::string json = serialize_rules_json(st->rules);
    g_file_set_contents(path, json.c_str(), static_cast<gssize>(json.size()), nullptr);
    g_free(path);
}

static void
load_book_txns(FlexBudgetPageState* st)
{
    if (!st) return;
    st->txns.clear();

    QofBook* book = gnc_get_current_book();
    if (!book) return;
    Account* root = gnc_book_get_root_account(book);
    if (!root) return;

    const int64_t now_ep = static_cast<int64_t>(std::time(nullptr));
    const int64_t lookback_ep = now_ep - static_cast<int64_t>(750) * 86400; // ~24 months

    GList* all_accts = gnc_account_get_descendants_sorted(root);
    for (GList* n = all_accts; n; n = n->next)
    {
        Account* a = GNC_ACCOUNT(n->data);
        if (!a) continue;
        const GNCAccountType t = xaccAccountGetType(a);
        if (t != ACCT_TYPE_EXPENSE && t != ACCT_TYPE_INCOME)
            continue;

        gchar* fn_raw = gnc_account_get_full_name(a);
        std::string full_name = fn_raw ? fn_raw : "";
        g_free(fn_raw);

        const bool is_inc = (t == ACCT_TYPE_INCOME);
        for (GList* sl = xaccAccountGetSplitList(a); sl; sl = sl->next)
        {
            Split* sp = GNC_SPLIT(sl->data);
            Transaction* tr = xaccSplitGetParent(sp);
            if (!tr) continue;
            int64_t ep = static_cast<int64_t>(xaccTransGetDate(tr));
            if (ep < lookback_ep)
                continue;

            double val = gnc_numeric_to_double(xaccSplitGetValue(sp));

            BudgetLedgerTxn btx;
            btx.post_epoch = ep;
            btx.account_name = full_name;
            const char* desc = xaccTransGetDescription(tr);
            btx.payee = desc ? desc : "";
            btx.is_income = is_inc;
            btx.amount = is_inc ? -val : val; // Expense splits are +; Income splits are -
            if (std::abs(btx.amount) > 0.005)
                st->txns.push_back(std::move(btx));
        }
    }
    g_list_free(all_accts);
}

static void
recompute_budget(FlexBudgetPageState* st)
{
    if (!st) return;
    if (st->rules.empty() && !st->txns.empty())
    {
        st->rules = seed_rules_from_history(st->txns, st->target_year, st->target_month, 3);
        if (!st->rules.empty())
            save_rules_to_disk(st);
    }
    const int64_t now_ep = static_cast<int64_t>(std::time(nullptr));
    st->summary = compute_flex_budget(
        st->rules, st->txns, st->target_year, st->target_month, now_ep, 6);
}

static gboolean
on_draw_pools(GtkWidget* widget, cairo_t* cr, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageFlexBudgetPrivate*>(user_data);
    const int w = gtk_widget_get_allocated_width(widget);
    const int h = gtk_widget_get_allocated_height(widget);

    cairo_set_source_rgb(cr, 0.99, 0.99, 1.0);
    cairo_paint(cr);

    if (!priv || !priv->state)
        return FALSE;

    const auto& s = priv->state->summary;
    const double pace_frac = (s.days_in_month > 0)
                                 ? static_cast<double>(s.day_of_month) / s.days_in_month
                                 : 0.5;

    struct BarItem
    {
        const char* label;
        double spent;
        double avail;
        double r, g, b;
    };
    std::vector<BarItem> bars = {
        {"Fixed Bills", s.fixed_spent, s.fixed_budgeted, 0.24, 0.48, 0.78},
        {"Unified Flex Pool", s.flex_spent, s.flex_budgeted, 0.13, 0.62, 0.52},
        {"Rollover Sinking Funds", s.rollover_spent, s.rollover_available, 0.55, 0.43, 0.75}
    };

    const double margin_l = 180.0;
    const double margin_r = 165.0;
    const double bar_w = std::max(80.0, w - margin_l - margin_r);
    const double bar_h = 22.0;
    double y = 18.0;

    for (const auto& b : bars)
    {
        cairo_set_source_rgb(cr, 0.18, 0.20, 0.24);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 11.5);
        cairo_move_to(cr, 14.0, y + 15.0);
        cairo_show_text(cr, b.label);

        // Background track
        cairo_set_source_rgb(cr, 0.90, 0.92, 0.95);
        cairo_rectangle(cr, margin_l, y, bar_w, bar_h);
        cairo_fill(cr);

        // Fill
        double frac = (b.avail > 0.01) ? std::min(1.0, std::max(0.0, b.spent / b.avail)) : 0.0;
        if (b.spent > b.avail + 0.01)
            cairo_set_source_rgb(cr, 0.80, 0.22, 0.25);
        else
            cairo_set_source_rgb(cr, b.r, b.g, b.b);
        cairo_rectangle(cr, margin_l, y, bar_w * frac, bar_h);
        cairo_fill(cr);

        // Month pace marker
        double px = margin_l + bar_w * std::clamp(pace_frac, 0.0, 1.0);
        cairo_set_source_rgb(cr, 0.15, 0.15, 0.15);
        cairo_set_line_width(cr, 1.5);
        cairo_move_to(cr, px, y - 3.0);
        cairo_line_to(cr, px, y + bar_h + 3.0);
        cairo_stroke(cr);

        // Right text
        cairo_set_source_rgb(cr, 0.20, 0.22, 0.26);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s / %s",
                      fmt_grouped_money(b.spent).c_str(),
                      fmt_grouped_money(b.avail).c_str());
        cairo_move_to(cr, margin_l + bar_w + 12.0, y + 15.0);
        cairo_show_text(cr, buf);

        y += 38.0;
    }

    (void)h;
    return FALSE;
}

static void
populate_ui_from_state(GncPluginPageFlexBudgetPrivate* priv)
{
    if (!priv || !priv->state)
        return;
    const auto& s = priv->state->summary;

    if (priv->lbl_month)
    {
        char mbuf[32];
        std::snprintf(mbuf, sizeof(mbuf), "<b>%04d-%02d</b>", s.year, s.month);
        gtk_label_set_markup(priv->lbl_month, mbuf);
    }

    if (priv->lbl_kpi_flex)
    {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s left (%s/day, %dd)",
                      fmt_grouped_money(s.flex_remaining).c_str(),
                      fmt_grouped_money(s.flex_daily_allowance).c_str(),
                      s.days_remaining);
        gtk_label_set_text(priv->lbl_kpi_flex, buf);
    }
    if (priv->lbl_kpi_fixed)
    {
        std::string txt = fmt_grouped_money(s.fixed_spent) + " / " + fmt_grouped_money(s.fixed_budgeted);
        gtk_label_set_text(priv->lbl_kpi_fixed, txt.c_str());
    }
    if (priv->lbl_kpi_rollover)
    {
        std::string txt = fmt_grouped_money(s.rollover_balance_end) + " end bal";
        gtk_label_set_text(priv->lbl_kpi_rollover, txt.c_str());
    }
    if (priv->lbl_kpi_unbudgeted)
    {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s (%zu accts)",
                      fmt_grouped_money(s.unbudgeted_spent).c_str(),
                      s.unbudgeted_categories.size());
        gtk_label_set_text(priv->lbl_kpi_unbudgeted, buf);
    }
    if (priv->lbl_kpi_cashflow)
    {
        std::string txt = fmt_signed_money(s.net_cashflow_left) +
                          " (Inc " + fmt_grouped_money(s.monthly_income) + ")";
        gtk_label_set_text(priv->lbl_kpi_cashflow, txt.c_str());
    }

    if (priv->pool_area)
        gtk_widget_queue_draw(GTK_WIDGET(priv->pool_area));

    if (priv->cat_store)
    {
        gtk_list_store_clear(priv->cat_store);
        for (size_t i = 0; i < s.categories.size(); ++i)
        {
            const auto& c = s.categories[i];
            GtkTreeIter iter;
            gtk_list_store_append(priv->cat_store, &iter);
            char pct_buf[32];
            std::snprintf(pct_buf, sizeof(pct_buf), "%.0f%%", c.pct_used);
            gtk_list_store_set(priv->cat_store, &iter,
                               0, static_cast<gint>(i),
                               1, c.rule.display_name.c_str(),
                               2, bucket_type_label(c.rule.bucket_type),
                               3, fmt_grouped_money(c.rollover_in).c_str(),
                               4, fmt_grouped_money(c.monthly_budget).c_str(),
                               5, fmt_grouped_money(c.available).c_str(),
                               6, fmt_grouped_money(c.spent).c_str(),
                               7, fmt_signed_money(c.remaining).c_str(),
                               8, fmt_grouped_money(c.rollover_out).c_str(),
                               9, pct_buf,
                               -1);
        }
    }

    if (priv->rollover_store)
    {
        gtk_list_store_clear(priv->rollover_store);
        int rcount = 0;
        for (const auto& c : s.categories)
        {
            if (c.rule.bucket_type != BudgetBucketType::Rollover)
                continue;
            ++rcount;
            GtkTreeIter iter;
            gtk_list_store_append(priv->rollover_store, &iter);
            std::string cap_str = (c.rule.rollover_cap > 0.01)
                                      ? fmt_grouped_money(c.rule.rollover_cap)
                                      : "Uncapped";
            gtk_list_store_set(priv->rollover_store, &iter,
                               0, c.rule.display_name.c_str(),
                               1, fmt_grouped_money(c.rollover_in).c_str(),
                               2, fmt_grouped_money(c.monthly_budget).c_str(),
                               3, fmt_grouped_money(c.available).c_str(),
                               4, fmt_grouped_money(c.spent).c_str(),
                               5, fmt_grouped_money(c.rollover_out).c_str(),
                               6, cap_str.c_str(),
                               -1);
        }
        if (priv->lbl_rollover_summary)
        {
            char buf[128];
            std::snprintf(buf, sizeof(buf),
                          "Rollover Sinking Funds: %d  |  Total Available: %s  |  Month-End Rollover Balance: %s",
                          rcount,
                          fmt_grouped_money(s.rollover_available).c_str(),
                          fmt_grouped_money(s.rollover_balance_end).c_str());
            gtk_label_set_text(priv->lbl_rollover_summary, buf);
        }
    }

    if (priv->unbud_store)
    {
        gtk_list_store_clear(priv->unbud_store);
        for (const auto& u : s.unbudgeted_categories)
        {
            GtkTreeIter iter;
            gtk_list_store_append(priv->unbud_store, &iter);
            gtk_list_store_set(priv->unbud_store, &iter,
                               0, u.first.c_str(),
                               1, fmt_grouped_money(u.second).c_str(),
                               2, u.second,
                               -1);
        }
    }
}

static bool
run_rule_editor_dialog(GtkWindow* parent, BudgetCategoryRule& rule, bool is_new)
{
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        is_new ? _("Add Budget Category") : _("Edit Budget Category"),
        parent,
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        _("_Cancel"), GTK_RESPONSE_CANCEL,
        _("_Save"), GTK_RESPONSE_OK,
        nullptr);

    GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
    gtk_box_pack_start(GTK_BOX(content), grid, TRUE, TRUE, 0);

    GtkWidget* ent_name = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(ent_name), rule.display_name.c_str());
    GtkWidget* ent_pat = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(ent_pat), rule.account_pattern.c_str());
    gtk_widget_set_size_request(ent_pat, 280, -1);

    GtkWidget* cmb_type = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_type), _("Fixed (Bills)"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_type), _("Flexible (Flex Pool)"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_type), _("Rollover (Sinking Fund)"));
    gtk_combo_box_set_active(GTK_COMBO_BOX(cmb_type), static_cast<int>(rule.bucket_type));

    GtkWidget* sp_budget = gtk_spin_button_new_with_range(0.0, 1000000.0, 25.0);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp_budget), rule.monthly_budget);

    GtkWidget* sp_init = gtk_spin_button_new_with_range(-100000.0, 1000000.0, 25.0);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp_init), rule.initial_rollover);

    GtkWidget* sp_cap = gtk_spin_button_new_with_range(0.0, 1000000.0, 50.0);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp_cap), rule.rollover_cap);

    auto attach_row = [&](int r, const char* lbl, GtkWidget* w) {
        GtkWidget* l = gtk_label_new(lbl);
        gtk_widget_set_halign(l, GTK_ALIGN_START);
        gtk_grid_attach(GTK_GRID(grid), l, 0, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), w, 1, r, 1, 1);
    };
    attach_row(0, _("Display Name:"), ent_name);
    attach_row(1, _("Account Pattern (substring):"), ent_pat);
    attach_row(2, _("Bucket Type:"), cmb_type);
    attach_row(3, _("Monthly Budget ($):"), sp_budget);
    attach_row(4, _("Initial Rollover Seed ($):"), sp_init);
    attach_row(5, _("Rollover Cap ($, 0=uncapped):"), sp_cap);

    gtk_widget_show_all(dlg);
    bool ok = (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK);
    if (ok)
    {
        rule.display_name = gtk_entry_get_text(GTK_ENTRY(ent_name));
        rule.account_pattern = gtk_entry_get_text(GTK_ENTRY(ent_pat));
        if (rule.display_name.empty())
            rule.display_name = rule.account_pattern;
        int bt = gtk_combo_box_get_active(GTK_COMBO_BOX(cmb_type));
        rule.bucket_type = (bt >= 0 && bt <= 2) ? static_cast<BudgetBucketType>(bt) : BudgetBucketType::Flexible;
        rule.monthly_budget = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_budget));
        rule.initial_rollover = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_init));
        rule.rollover_cap = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_cap));
    }
    gtk_widget_destroy(dlg);
    return ok && !rule.account_pattern.empty();
}

static void
on_prev_month_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageFlexBudgetPrivate*>(user_data);
    if (!priv || !priv->state) return;
    --priv->state->target_month;
    if (priv->state->target_month < 1)
    {
        priv->state->target_month = 12;
        --priv->state->target_year;
    }
    recompute_budget(priv->state);
    populate_ui_from_state(priv);
}

static void
on_next_month_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageFlexBudgetPrivate*>(user_data);
    if (!priv || !priv->state) return;
    ++priv->state->target_month;
    if (priv->state->target_month > 12)
    {
        priv->state->target_month = 1;
        ++priv->state->target_year;
    }
    recompute_budget(priv->state);
    populate_ui_from_state(priv);
}

static void
on_refresh_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageFlexBudgetPrivate*>(user_data);
    load_book_txns(priv->state);
    recompute_budget(priv->state);
    populate_ui_from_state(priv);
}

static void
on_seed_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageFlexBudgetPrivate*>(user_data);
    if (!priv || !priv->state) return;
    auto seeded = seed_rules_from_history(
        priv->state->txns, priv->state->target_year, priv->state->target_month, 3);
    if (!seeded.empty())
    {
        priv->state->rules = std::move(seeded);
        save_rules_to_disk(priv->state);
        recompute_budget(priv->state);
        populate_ui_from_state(priv);
    }
}

static void
on_add_rule_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageFlexBudgetPrivate*>(user_data);
    if (!priv || !priv->state) return;
    GtkWidget* top = priv->root_widget ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    BudgetCategoryRule rule;
    rule.id = "rule_" + std::to_string(priv->state->rules.size() + 1);
    if (run_rule_editor_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr, rule, true))
    {
        priv->state->rules.push_back(std::move(rule));
        save_rules_to_disk(priv->state);
        recompute_budget(priv->state);
        populate_ui_from_state(priv);
    }
}

static void
on_edit_selected_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageFlexBudgetPrivate*>(user_data);
    if (!priv || !priv->state || !priv->cat_view) return;

    GtkTreeSelection* sel = gtk_tree_view_get_selection(priv->cat_view);
    GtkTreeModel* model = nullptr;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter))
        return;

    gint idx = -1;
    gtk_tree_model_get(model, &iter, 0, &idx, -1);
    if (idx < 0 || static_cast<size_t>(idx) >= priv->state->rules.size())
        return;

    GtkWidget* top = priv->root_widget ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    if (run_rule_editor_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr,
                               priv->state->rules[static_cast<size_t>(idx)], false))
    {
        save_rules_to_disk(priv->state);
        recompute_budget(priv->state);
        populate_ui_from_state(priv);
    }
}

static void
on_delete_selected_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageFlexBudgetPrivate*>(user_data);
    if (!priv || !priv->state || !priv->cat_view) return;

    GtkTreeSelection* sel = gtk_tree_view_get_selection(priv->cat_view);
    GtkTreeModel* model = nullptr;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter))
        return;

    gint idx = -1;
    gtk_tree_model_get(model, &iter, 0, &idx, -1);
    if (idx < 0 || static_cast<size_t>(idx) >= priv->state->rules.size())
        return;

    priv->state->rules.erase(priv->state->rules.begin() + idx);
    save_rules_to_disk(priv->state);
    recompute_budget(priv->state);
    populate_ui_from_state(priv);
}

static void
on_add_unbudgeted_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageFlexBudgetPrivate*>(user_data);
    if (!priv || !priv->state || !priv->unbud_view) return;

    GtkTreeSelection* sel = gtk_tree_view_get_selection(priv->unbud_view);
    GtkTreeModel* model = nullptr;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter))
        return;

    gchar* acct = nullptr;
    gdouble amt = 0.0;
    gtk_tree_model_get(model, &iter, 0, &acct, 2, &amt, -1);
    std::string acct_str = acct ? acct : "";
    g_free(acct);

    BudgetCategoryRule rule;
    rule.id = "rule_" + std::to_string(priv->state->rules.size() + 1);
    rule.account_pattern = acct_str;
    auto pos = acct_str.rfind(':');
    rule.display_name = (pos != std::string::npos) ? acct_str.substr(pos + 1) : acct_str;
    rule.bucket_type = suggest_bucket_type(acct_str);
    rule.monthly_budget = std::round(amt);

    GtkWidget* top = priv->root_widget ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    if (run_rule_editor_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr, rule, true))
    {
        priv->state->rules.push_back(std::move(rule));
        save_rules_to_disk(priv->state);
        recompute_budget(priv->state);
        populate_ui_from_state(priv);
    }
}

static void
show_flex_budget_help_dialog(GtkWindow* parent)
{
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        _("Flex & Rollover Budgeting Help"),
        parent,
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        _("_Close"), GTK_RESPONSE_CLOSE,
        nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 640, 420);

    GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget* nb = gtk_notebook_new();
    gtk_container_set_border_width(GTK_CONTAINER(nb), 8);
    gtk_box_pack_start(GTK_BOX(content), nb, TRUE, TRUE, 0);

    auto add_tab = [&](const char* title, const char* body) {
        GtkWidget* sw = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        GtkWidget* tv = gtk_text_view_new();
        gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
        gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(tv), FALSE);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_left_margin(GTK_TEXT_VIEW(tv), 10);
        gtk_text_view_set_right_margin(GTK_TEXT_VIEW(tv), 10);
        gtk_text_view_set_top_margin(GTK_TEXT_VIEW(tv), 8);
        gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(tv), 8);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)), body, -1);
        gtk_container_add(GTK_CONTAINER(sw), tv);
        gtk_notebook_append_page(GTK_NOTEBOOK(nb), sw, gtk_label_new(title));
    };

    add_tab(_("3-Bucket Model"),
        "FLEX & ROLLOVER BUDGETING\n\n"
        "1. Fixed (Bills): Predictable monthly obligations (mortgage, utilities, insurance).\n"
        "2. Flexible (Unified Flex Pool): Discretionary categories (groceries, dining, shopping) share\n"
        "   one Flex Pool remaining balance and a Safe Daily Flex Allowance for the rest of the month.\n"
        "3. Rollover (Sinking Funds): Irregular expenses (travel, auto repair, medical) carry unspent\n"
        "   balances forward month-to-month (optionally capped).\n\n"
        "• Rules are saved in flex-budget.json in your GnuCash user config directory.\n"
        "• Press F1 anytime while on this tab to reopen this Help window.\n");

    add_tab(_("Quick Setup"),
        "QUICK SETUP & EDITING\n\n"
        "• Click 'Auto-Seed 3m Avg' to generate starter rules from your last 3 months of expenses.\n"
        "• Use the 'Unbudgeted Expenses' tab to catch any expense accounts not yet covered by a rule\n"
        "  and click 'Add Selected to Budget'.\n"
        "• Select any row in the main table and click 'Edit Selected' to switch its Bucket Type\n"
        "  (Fixed / Flexible / Rollover) or adjust its monthly target.\n");

    gtk_widget_show_all(dlg);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

static void
on_help_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageFlexBudgetPrivate*>(user_data);
    GtkWidget* top = (priv && priv->root_widget) ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    show_flex_budget_help_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
}

static void
on_flex_budget_f1_help(GncPluginPage* page)
{
    auto* priv = static_cast<GncPluginPageFlexBudgetPrivate*>(
        g_type_instance_get_private(reinterpret_cast<GTypeInstance*>(page), GNC_TYPE_PLUGIN_PAGE_FLEX_BUDGET));
    GtkWidget* top = (priv && priv->root_widget) ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    show_flex_budget_help_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
}

static GtkWidget*
make_tree_view_scrolled(GtkTreeModel* model,
                        const std::vector<std::pair<const char*, int>>& cols,
                        const std::vector<bool>& right_align,
                        GtkTreeView** out_tv = nullptr)
{
    GtkWidget* tv = gtk_tree_view_new_with_model(model);
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(tv), TRUE);
    for (size_t i = 0; i < cols.size(); ++i)
    {
        GtkCellRenderer* r = gtk_cell_renderer_text_new();
        if (i < right_align.size() && right_align[i])
            g_object_set(r, "xalign", 1.0f, nullptr);
        GtkTreeViewColumn* c = gtk_tree_view_column_new_with_attributes(
            cols[i].first, r, "text", cols[i].second, nullptr);
        gtk_tree_view_column_set_sort_column_id(c, cols[i].second);
        gtk_tree_view_column_set_resizable(c, TRUE);
        gtk_tree_view_append_column(GTK_TREE_VIEW(tv), c);
    }
    if (out_tv)
        *out_tv = GTK_TREE_VIEW(tv);
    GtkWidget* sw = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(sw), tv);
    return sw;
}

} // namespace

G_DEFINE_TYPE_WITH_PRIVATE(GncPluginPageFlexBudget, gnc_plugin_page_flex_budget, GNC_TYPE_PLUGIN_PAGE)

#define GNC_PLUGIN_PAGE_FLEX_BUDGET_GET_PRIVATE(o) \
    ((GncPluginPageFlexBudgetPrivate*)gnc_plugin_page_flex_budget_get_instance_private(GNC_PLUGIN_PAGE_FLEX_BUDGET(o)))

static void gnc_plugin_page_flex_budget_finalize(GObject* object);
static GtkWidget* gnc_plugin_page_flex_budget_create_widget(GncPluginPage* plugin_page);
static void gnc_plugin_page_flex_budget_destroy_widget(GncPluginPage* plugin_page);
static void gnc_plugin_page_flex_budget_save_page(GncPluginPage*, GKeyFile*, const gchar*) {}
static GncPluginPage* gnc_plugin_page_flex_budget_recreate_page(GtkWidget*, GKeyFile*, const gchar*)
{
    return gnc_plugin_page_flex_budget_new();
}

static void
gnc_plugin_page_flex_budget_class_init(GncPluginPageFlexBudgetClass* klass)
{
    GObjectClass* object_class = G_OBJECT_CLASS(klass);
    GncPluginPageClass* gnc_plugin_class = GNC_PLUGIN_PAGE_CLASS(klass);

    object_class->finalize = gnc_plugin_page_flex_budget_finalize;

    gnc_plugin_class->tab_icon = GNC_ICON_BUDGET;
    gnc_plugin_class->plugin_name = GNC_PLUGIN_PAGE_FLEX_BUDGET_NAME;
    gnc_plugin_class->create_widget = gnc_plugin_page_flex_budget_create_widget;
    gnc_plugin_class->destroy_widget = gnc_plugin_page_flex_budget_destroy_widget;
    gnc_plugin_class->save_page = gnc_plugin_page_flex_budget_save_page;
    gnc_plugin_class->recreate_page = gnc_plugin_page_flex_budget_recreate_page;
}

static void
gnc_plugin_page_flex_budget_init(GncPluginPageFlexBudget* page)
{
    auto* priv = GNC_PLUGIN_PAGE_FLEX_BUDGET_GET_PRIVATE(page);
    priv->owner_page = page;
    priv->state = new FlexBudgetPageState();

    std::time_t now = std::time(nullptr);
    std::tm tm_now{};
    localtime_r(&now, &tm_now);
    priv->state->target_year = tm_now.tm_year + 1900;
    priv->state->target_month = tm_now.tm_mon + 1;

    load_rules_from_disk(priv->state);
    gnc_plugin_page_add_book(GNC_PLUGIN_PAGE(page), gnc_get_current_book());
}

static void
gnc_plugin_page_flex_budget_finalize(GObject* object)
{
    g_return_if_fail(GNC_IS_PLUGIN_PAGE_FLEX_BUDGET(object));
    auto* page = GNC_PLUGIN_PAGE_FLEX_BUDGET(object);
    auto* priv = GNC_PLUGIN_PAGE_FLEX_BUDGET_GET_PRIVATE(page);
    delete priv->state;
    priv->state = nullptr;
    G_OBJECT_CLASS(gnc_plugin_page_flex_budget_parent_class)->finalize(object);
}

static GtkWidget*
gnc_plugin_page_flex_budget_create_widget(GncPluginPage* plugin_page)
{
    auto* page = GNC_PLUGIN_PAGE_FLEX_BUDGET(plugin_page);
    auto* priv = GNC_PLUGIN_PAGE_FLEX_BUDGET_GET_PRIVATE(page);
    if (priv->root_widget)
        return priv->root_widget;

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(root), 8);
    priv->root_widget = root;

    // Header bar
    GtkWidget* tbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* title = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(title), _("<b>Flex &amp; Rollover Budgeting</b>"));
    gtk_box_pack_start(GTK_BOX(tbar), title, FALSE, FALSE, 4);

    GtkWidget* btn_prev = gtk_button_new_with_label("<");
    g_signal_connect(btn_prev, "clicked", G_CALLBACK(on_prev_month_clicked), priv);
    gtk_box_pack_start(GTK_BOX(tbar), btn_prev, FALSE, FALSE, 0);

    GtkWidget* lbl_m = gtk_label_new("");
    priv->lbl_month = GTK_LABEL(lbl_m);
    gtk_box_pack_start(GTK_BOX(tbar), lbl_m, FALSE, FALSE, 4);

    GtkWidget* btn_next = gtk_button_new_with_label(">");
    g_signal_connect(btn_next, "clicked", G_CALLBACK(on_next_month_clicked), priv);
    gtk_box_pack_start(GTK_BOX(tbar), btn_next, FALSE, FALSE, 0);

    GtkWidget* btn_help = gtk_button_new_with_label(_("Help (F1)"));
    g_signal_connect(btn_help, "clicked", G_CALLBACK(on_help_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_help, FALSE, FALSE, 0);

    GtkWidget* btn_refresh = gtk_button_new_with_label(_("Refresh"));
    gtk_style_context_add_class(gtk_widget_get_style_context(btn_refresh), "suggested-action");
    g_signal_connect(btn_refresh, "clicked", G_CALLBACK(on_refresh_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_refresh, FALSE, FALSE, 0);

    GtkWidget* btn_seed = gtk_button_new_with_label(_("Auto-Seed 3m Avg"));
    g_signal_connect(btn_seed, "clicked", G_CALLBACK(on_seed_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_seed, FALSE, FALSE, 0);

    GtkWidget* btn_add = gtk_button_new_with_label(_("Add Category"));
    g_signal_connect(btn_add, "clicked", G_CALLBACK(on_add_rule_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_add, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(root), tbar, FALSE, FALSE, 0);

    // 5 KPI Cards
    GtkWidget* kpi_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous(GTK_BOX(kpi_row), TRUE);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Flex Pool Remaining"), &priv->lbl_kpi_flex), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Fixed Bills"), &priv->lbl_kpi_fixed), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Rollover Sinking Funds"), &priv->lbl_kpi_rollover), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Unbudgeted Spend"), &priv->lbl_kpi_unbudgeted), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Monthly Net Cashflow"), &priv->lbl_kpi_cashflow), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), kpi_row, FALSE, FALSE, 2);

    // Notebook
    GtkWidget* nb = gtk_notebook_new();
    gtk_box_pack_start(GTK_BOX(root), nb, TRUE, TRUE, 0);

    // Tab 1: Overview & Flex Pool
    GtkWidget* tab_ov = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_ov), 6);

    GtkWidget* pool_da = gtk_drawing_area_new();
    gtk_widget_set_size_request(pool_da, -1, 130);
    priv->pool_area = GTK_DRAWING_AREA(pool_da);
    g_signal_connect(pool_da, "draw", G_CALLBACK(on_draw_pools), priv);
    gtk_box_pack_start(GTK_BOX(tab_ov), pool_da, FALSE, FALSE, 0);

    GtkWidget* cat_actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* btn_edit = gtk_button_new_with_label(_("Edit Selected"));
    g_signal_connect(btn_edit, "clicked", G_CALLBACK(on_edit_selected_clicked), priv);
    GtkWidget* btn_del = gtk_button_new_with_label(_("Delete Selected"));
    g_signal_connect(btn_del, "clicked", G_CALLBACK(on_delete_selected_clicked), priv);
    gtk_box_pack_start(GTK_BOX(cat_actions), btn_edit, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cat_actions), btn_del, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab_ov), cat_actions, FALSE, FALSE, 0);

    priv->cat_store = gtk_list_store_new(10,
        G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* cat_sw = make_tree_view_scrolled(
        GTK_TREE_MODEL(priv->cat_store),
        {{"Category", 1}, {"Bucket", 2}, {"Rollover In", 3}, {"Budget", 4},
         {"Available", 5}, {"Spent", 6}, {"Remaining", 7}, {"Rollover Out", 8}, {"Used", 9}},
        {false, false, true, true, true, true, true, true, true},
        &priv->cat_view);
    gtk_box_pack_start(GTK_BOX(tab_ov), cat_sw, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_ov, gtk_label_new(_("Overview & Flex Pool")));

    // Tab 2: Rollover Sinking Funds
    GtkWidget* tab_roll = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_roll), 6);
    GtkWidget* roll_sum = gtk_label_new("");
    gtk_widget_set_halign(roll_sum, GTK_ALIGN_START);
    priv->lbl_rollover_summary = GTK_LABEL(roll_sum);
    gtk_box_pack_start(GTK_BOX(tab_roll), roll_sum, FALSE, FALSE, 2);

    priv->rollover_store = gtk_list_store_new(7,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* roll_sw = make_tree_view_scrolled(
        GTK_TREE_MODEL(priv->rollover_store),
        {{"Sinking Fund", 0}, {"Rollover In", 1}, {"Monthly Add", 2},
         {"Available", 3}, {"Spent", 4}, {"Rollover Out", 5}, {"Cap", 6}},
        {false, true, true, true, true, true, true});
    gtk_box_pack_start(GTK_BOX(tab_roll), roll_sw, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_roll, gtk_label_new(_("Rollover Sinking Funds")));

    // Tab 3: Unbudgeted Expenses
    GtkWidget* tab_unbud = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_unbud), 6);
    GtkWidget* unbud_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* btn_add_unbud = gtk_button_new_with_label(_("Add Selected to Budget"));
    g_signal_connect(btn_add_unbud, "clicked", G_CALLBACK(on_add_unbudgeted_clicked), priv);
    gtk_box_pack_start(GTK_BOX(unbud_bar), btn_add_unbud, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab_unbud), unbud_bar, FALSE, FALSE, 0);

    priv->unbud_store = gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_DOUBLE);
    GtkWidget* unbud_sw = make_tree_view_scrolled(
        GTK_TREE_MODEL(priv->unbud_store),
        {{"Unmatched Expense Account", 0}, {"Spent This Month", 1}},
        {false, true},
        &priv->unbud_view);
    gtk_box_pack_start(GTK_BOX(tab_unbud), unbud_sw, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_unbud, gtk_label_new(_("Unbudgeted Expenses")));

    g_object_set_data(G_OBJECT(plugin_page), "gnc-page-help-fn",
                      reinterpret_cast<gpointer>(on_flex_budget_f1_help));

    gtk_widget_show_all(root);
    load_book_txns(priv->state);
    recompute_budget(priv->state);
    populate_ui_from_state(priv);
    return root;
}

static void
gnc_plugin_page_flex_budget_destroy_widget(GncPluginPage* plugin_page)
{
    auto* page = GNC_PLUGIN_PAGE_FLEX_BUDGET(plugin_page);
    auto* priv = GNC_PLUGIN_PAGE_FLEX_BUDGET_GET_PRIVATE(page);
    if (priv->root_widget)
    {
        if (priv->cat_store) g_object_unref(priv->cat_store);
        if (priv->rollover_store) g_object_unref(priv->rollover_store);
        if (priv->unbud_store) g_object_unref(priv->unbud_store);
        priv->cat_store = nullptr;
        priv->rollover_store = nullptr;
        priv->unbud_store = nullptr;
        priv->cat_view = nullptr;
        priv->unbud_view = nullptr;
        priv->pool_area = nullptr;
        priv->root_widget = nullptr;
    }
}

extern "C" GncPluginPage*
gnc_plugin_page_flex_budget_new(void)
{
    auto* page = GNC_PLUGIN_PAGE_FLEX_BUDGET(g_object_new(GNC_TYPE_PLUGIN_PAGE_FLEX_BUDGET, nullptr));
    g_object_set(G_OBJECT(page), "page-name", _("Flex & Rollover Budget"), nullptr);
    return GNC_PLUGIN_PAGE(page);
}
