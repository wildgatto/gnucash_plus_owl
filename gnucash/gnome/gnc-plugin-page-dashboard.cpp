/********************************************************************
 * gnc-plugin-page-dashboard.cpp -- Unified Home Dashboard, Cairo   *
 * Cashflow Sankey, and Subscription / Bill Radar page for GnuCash. *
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
#include <vector>

#include "Account.h"
#include "Split.h"
#include "Transaction.h"
#include "gnc-dashboard-engine.hpp"
#include "gnc-filepath-utils.h"
#include "gnc-icons.h"
#include "gnc-main-window.h"
#include "gnc-plugin-page-dashboard.h"
#include "gnc-plugin-page-estate.h"
#include "gnc-plugin-page-retirement.h"
#include "gnc-session.h"
#include "gnc-state.h"
#include "gnc-ui-util.h"

using namespace gnc::dashboard;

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

std::string fmt_compact_money(double v)
{
    double av = std::abs(v);
    const char* sign = (v < -0.5) ? "-" : "";
    if (av >= 1e6)
    {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s$%.2fM", sign, av / 1e6);
        return buf;
    }
    return fmt_grouped_money(v);
}

std::string fmt_epoch_iso(int64_t epoch)
{
    int y = 0, m = 0, d = 0;
    epoch_to_ymd(epoch, y, m, d);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, m, d);
    return buf;
}

std::string to_lower_copy(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

struct DashboardPageState
{
    double total_assets = 0.0;
    double total_liabilities = 0.0;
    double net_worth = 0.0;
    double liquid_checking = 0.0;

    std::vector<MonthlyNetWorthPoint> nw_trend;
    std::vector<LedgerTxn> all_txns;
    std::vector<CategoryVarianceRow> variance_rows;
    SankeySummary sankey;
    std::vector<RecurringBill> recurring_bills;
    SafeToSpendProjection safe_proj;
};

struct GncPluginPageDashboardPrivate
{
    GncPluginPageDashboard* owner_page = nullptr;
    GtkWidget* root_widget = nullptr;
    GtkComboBoxText* combo_period = nullptr;

    // KPI Cards
    GtkLabel* lbl_kpi_nw = nullptr;
    GtkLabel* lbl_kpi_safe30 = nullptr;
    GtkLabel* lbl_kpi_cashflow = nullptr;
    GtkLabel* lbl_kpi_owl = nullptr;
    GtkLabel* lbl_kpi_estate = nullptr;

    // Tab 1: Overview & Sankey
    GtkDrawingArea* sankey_area = nullptr;
    GtkDrawingArea* nw_area = nullptr;
    GtkListStore* var_store = nullptr;

    // Tab 2: Subscription & Bill Radar
    GtkLabel* lbl_radar_summary = nullptr;
    GtkListStore* radar_store = nullptr;

    // Tab 3: Safe-to-Spend Calendar
    GtkLabel* lbl_safe_summary = nullptr;
    GtkDrawingArea* safe_area = nullptr;
    GtkListStore* cal_store = nullptr;

    DashboardPageState* state = nullptr;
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

static std::string
read_owl_kpi_summary()
{
    GKeyFile* st = gnc_state_get_current();
    if (!st || !g_key_file_has_group(st, "RetirementPlanner"))
        return "Open Owl Planner";

    GError* err = nullptr;
    double td = g_key_file_get_double(st, "RetirementPlanner", "last_end_tax_deferred_real", &err);
    if (err) { g_clear_error(&err); td = -1.0; }
    double roth = g_key_file_get_double(st, "RetirementPlanner", "last_end_tax_free_real", &err);
    if (err) { g_clear_error(&err); roth = -1.0; }

    if (td >= 0.0 || roth >= 0.0)
        return "Horizon: " + fmt_compact_money(std::max(0.0, td) + std::max(0.0, roth));
    return "Ready (Run Owl)";
}

static std::string
read_estate_kpi_summary()
{
    auto scan_kf = [](GKeyFile* kf) -> std::string {
        if (!kf || !g_key_file_has_group(kf, "EstateChecklistItems"))
            return {};
        int done = 0, tot = 0;
        int n_items = g_key_file_get_integer(kf, "EstateChecklistItems", "count", nullptr);
        for (int i = 0; i < n_items; ++i)
        {
            gchar* v = g_key_file_get_string(kf, "EstateChecklistItems", ("item_" + std::to_string(i)).c_str(), nullptr);
            if (!v) continue;
            ++tot;
            if (v[0] == '1') ++done;
            g_free(v);
        }
        int n_ben = g_key_file_get_integer(kf, "EstateBeneficiaries", "count", nullptr);
        for (int i = 0; i < n_ben; ++i)
        {
            gchar* v = g_key_file_get_string(kf, "EstateBeneficiaries", ("ben_" + std::to_string(i)).c_str(), nullptr);
            if (!v) continue;
            ++tot;
            if (v[0] == '1') ++done;
            g_free(v);
        }
        if (tot <= 0) return {};
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.0f%% (%d/%d)", (100.0 * done / tot), done, tot);
        return buf;
    };

    gchar* cfg = gnc_build_userdata_path("estate-plan.conf");
    std::string res;
    if (cfg)
    {
        GKeyFile* kf = g_key_file_new();
        if (g_key_file_load_from_file(kf, cfg, G_KEY_FILE_NONE, nullptr))
            res = scan_kf(kf);
        g_key_file_free(kf);
        g_free(cfg);
    }
    if (res.empty())
        res = scan_kf(gnc_state_get_current());
    return res.empty() ? "Not Started" : res;
}

static void
load_book_data(GncPluginPageDashboardPrivate* priv)
{
    if (!priv || !priv->state)
        return;
    auto& st = *priv->state;
    st = DashboardPageState{};

    QofBook* book = gnc_get_current_book();
    if (!book)
        return;
    Account* root = gnc_book_get_root_account(book);
    if (!root)
        return;

    const gnc_commodity* def_curr = gnc_default_currency();
    const int64_t now_ep = static_cast<int64_t>(std::time(nullptr));
    int cur_y = 0, cur_m = 0, cur_d = 0;
    epoch_to_ymd(now_ep, cur_y, cur_m, cur_d);

    // Build 12 month-end timestamps for Net Worth trend
    std::vector<int64_t> month_ends(12, now_ep);
    st.nw_trend.resize(12);
    {
        int y = cur_y, m = cur_m;
        for (int idx = 11; idx >= 0; --idx)
        {
            char lbuf[16];
            std::snprintf(lbuf, sizeof(lbuf), "%04d-%02d", y, m);
            st.nw_trend[static_cast<size_t>(idx)].year = y;
            st.nw_trend[static_cast<size_t>(idx)].month = m;
            st.nw_trend[static_cast<size_t>(idx)].label = lbuf;
            if (idx == 11)
            {
                month_ends[static_cast<size_t>(idx)] = now_ep;
            }
            else
            {
                int ny = y, nm = m + 1;
                if (nm > 12) { nm = 1; ++ny; }
                month_ends[static_cast<size_t>(idx)] = ymd_to_epoch(ny, nm, 1) - 1;
            }
            --m;
            if (m < 1) { m = 12; --y; }
        }
    }

    const int64_t lookback_18m = now_ep - static_cast<int64_t>(550) * 86400;

    GList* all_accts = gnc_account_get_descendants_sorted(root);
    for (GList* n = all_accts; n; n = n->next)
    {
        Account* a = GNC_ACCOUNT(n->data);
        if (!a) continue;
        const GNCAccountType t = xaccAccountGetType(a);
        const bool is_leaf = (gnc_account_n_children(a) == 0);
        if (!is_leaf && xaccAccountGetPlaceholder(a))
            continue;

        const bool is_asset_type = (t == ACCT_TYPE_BANK || t == ACCT_TYPE_CASH ||
                                    t == ACCT_TYPE_ASSET || t == ACCT_TYPE_STOCK ||
                                    t == ACCT_TYPE_MUTUAL || t == ACCT_TYPE_RECEIVABLE);
        const bool is_liab_type = (t == ACCT_TYPE_CREDIT || t == ACCT_TYPE_LIABILITY ||
                                   t == ACCT_TYPE_PAYABLE);

        if (is_asset_type || is_liab_type)
        {
            double cur_bal = gnc_numeric_to_double(
                xaccAccountGetBalanceInCurrency(a, def_curr, FALSE));
            if (is_asset_type)
            {
                st.total_assets += cur_bal;
                if (t == ACCT_TYPE_BANK || t == ACCT_TYPE_CASH)
                {
                    gchar* fn = gnc_account_get_full_name(a);
                    std::string low = to_lower_copy(fn ? fn : "");
                    g_free(fn);
                    if (low.find("checking") != std::string::npos ||
                        low.find("flagship") != std::string::npos ||
                        low.find("cash") != std::string::npos)
                        st.liquid_checking += std::max(0.0, cur_bal);
                }
            }
            else
            {
                st.total_liabilities += std::abs(cur_bal);
            }

            // Approximate historical month-end balances by walking splits backward from cur_bal
            // (exact for cash/bank/credit/liability; cost-basis-based for investments)
            std::vector<double> deltas_after(12, 0.0);
            for (GList* sl = xaccAccountGetSplitList(a); sl; sl = sl->next)
            {
                Split* sp = GNC_SPLIT(sl->data);
                Transaction* tr = xaccSplitGetParent(sp);
                if (!tr) continue;
                int64_t tep = static_cast<int64_t>(xaccTransGetDate(tr));
                if (tep <= month_ends[0]) continue;
                double sv = gnc_numeric_to_double(xaccSplitGetValue(sp));
                for (size_t mi = 0; mi < 12; ++mi)
                {
                    if (tep > month_ends[mi])
                        deltas_after[mi] += sv;
                }
            }
            for (size_t mi = 0; mi < 12; ++mi)
            {
                double b_m = cur_bal - deltas_after[mi];
                if (is_asset_type)
                    st.nw_trend[mi].assets += b_m;
                else
                    st.nw_trend[mi].liabilities += std::abs(b_m);
            }
        }
        else if (t == ACCT_TYPE_INCOME || t == ACCT_TYPE_EXPENSE)
        {
            gchar* full = gnc_account_get_full_name(a);
            std::string full_s = full ? full : "";
            g_free(full);

            // Use leaf name (or 2nd-level category) for clean grouping
            const char* leaf_name = xaccAccountGetName(a);
            std::string cat = leaf_name ? leaf_name : full_s;
            std::string low_full = to_lower_copy(full_s);
            const bool is_tax = (t == ACCT_TYPE_EXPENSE) &&
                (low_full.find("tax") != std::string::npos ||
                 low_full.find("irs") != std::string::npos ||
                 low_full.find("medicare") != std::string::npos ||
                 low_full.find("social security") != std::string::npos);

            for (GList* sl = xaccAccountGetSplitList(a); sl; sl = sl->next)
            {
                Split* sp = GNC_SPLIT(sl->data);
                Transaction* tr = xaccSplitGetParent(sp);
                if (!tr) continue;
                int64_t tep = static_cast<int64_t>(xaccTransGetDate(tr));
                if (tep < lookback_18m || tep > now_ep + 86400)
                    continue;

                double val = gnc_numeric_to_double(xaccSplitGetValue(sp));
                double amt = (t == ACCT_TYPE_INCOME) ? -val : val;
                if (amt <= 0.01)
                    continue;

                const char* desc = xaccTransGetDescription(tr);
                LedgerTxn lt;
                lt.post_epoch = tep;
                lt.payee = (desc && *desc) ? desc : cat;
                lt.category = cat;
                lt.amount = amt;
                lt.is_income = (t == ACCT_TYPE_INCOME);
                lt.is_tax = is_tax;
                st.all_txns.push_back(std::move(lt));
            }
        }
    }
    g_list_free(all_accts);

    st.net_worth = st.total_assets - st.total_liabilities;
    for (auto& pt : st.nw_trend)
        pt.net_worth = pt.assets - pt.liabilities;

    // Fallback if no account had "checking" in its name: sum all BANK accounts
    if (st.liquid_checking < 1.0 && root)
    {
        GList* all2 = gnc_account_get_descendants_sorted(root);
        for (GList* n = all2; n; n = n->next)
        {
            Account* a = GNC_ACCOUNT(n->data);
            if (a && xaccAccountGetType(a) == ACCT_TYPE_BANK && gnc_account_n_children(a) == 0)
            {
                double b = gnc_numeric_to_double(xaccAccountGetBalanceInCurrency(a, def_curr, FALSE));
                if (b > 0.0) st.liquid_checking += b;
            }
        }
        g_list_free(all2);
    }

    // Period bounds for Cashflow Sankey
    int period_idx = priv->combo_period
        ? gtk_combo_box_get_active(GTK_COMBO_BOX(priv->combo_period))
        : 2;
    int64_t start_ep = now_ep - static_cast<int64_t>(365) * 86400;
    if (period_idx == 0)
        start_ep = now_ep - static_cast<int64_t>(30) * 86400;
    else if (period_idx == 1)
        start_ep = now_ep - static_cast<int64_t>(90) * 86400;
    else if (period_idx == 3)
        start_ep = ymd_to_epoch(cur_y, 1, 1);

    st.sankey = compute_cashflow_sankey(st.all_txns, start_ep, now_ep, 6);
    st.variance_rows = compute_category_variance(st.all_txns, cur_y, cur_m);
    st.recurring_bills = detect_recurring_bills(st.all_txns, now_ep, 3.0);
    st.safe_proj = project_safe_to_spend(st.liquid_checking, st.recurring_bills, now_ep, 90);
}

static void
populate_ui_from_state(GncPluginPageDashboardPrivate* priv)
{
    if (!priv || !priv->state)
        return;
    const auto& st = *priv->state;

    // 1. KPI Cards
    if (priv->lbl_kpi_nw)
    {
        double delta = st.nw_trend.size() >= 2
            ? (st.nw_trend.back().net_worth - st.nw_trend.front().net_worth)
            : 0.0;
        std::string txt = fmt_compact_money(st.net_worth) +
            " (" + (delta >= 0 ? "+" : "") + fmt_compact_money(delta) + " 12m)";
        gtk_label_set_text(priv->lbl_kpi_nw, txt.c_str());
    }
    if (priv->lbl_kpi_safe30)
    {
        std::string txt = fmt_compact_money(st.safe_proj.safe_30d) +
            " (Bills: " + fmt_compact_money(st.safe_proj.bills_30d) + ")";
        gtk_label_set_text(priv->lbl_kpi_safe30, txt.c_str());
    }
    if (priv->lbl_kpi_cashflow)
    {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%s%s (%.1f%% saved)",
                      st.sankey.net_savings >= 0 ? "+" : "",
                      fmt_compact_money(st.sankey.net_savings).c_str(),
                      st.sankey.savings_rate_pct);
        gtk_label_set_text(priv->lbl_kpi_cashflow, buf);
    }
    if (priv->lbl_kpi_owl)
        gtk_label_set_text(priv->lbl_kpi_owl, read_owl_kpi_summary().c_str());
    if (priv->lbl_kpi_estate)
        gtk_label_set_text(priv->lbl_kpi_estate, read_estate_kpi_summary().c_str());

    // 2. MoM Spending Variance table
    if (priv->var_store)
    {
        gtk_list_store_clear(priv->var_store);
        for (const auto& r : st.variance_rows)
        {
            char pct_buf[32];
            if (r.prev_month > 0.01)
                std::snprintf(pct_buf, sizeof(pct_buf), "%+.1f%%", r.pct_change);
            else
                std::snprintf(pct_buf, sizeof(pct_buf), "—");
            const char* color = (r.delta_vs_prev > 25.0) ? "#c62828"
                              : (r.delta_vs_prev < -25.0 ? "#2e7d32" : "#37474f");
            GtkTreeIter it;
            gtk_list_store_append(priv->var_store, &it);
            gtk_list_store_set(priv->var_store, &it,
                               0, r.category.c_str(),
                               1, fmt_grouped_money(r.current_month).c_str(),
                               2, fmt_grouped_money(r.prev_month).c_str(),
                               3, fmt_grouped_money(r.avg_3m).c_str(),
                               4, ((r.delta_vs_prev >= 0 ? "+" : "") + fmt_grouped_money(r.delta_vs_prev)).c_str(),
                               5, pct_buf,
                               6, color,
                               -1);
        }
    }

    // 3. Subscription & Bill Radar table
    if (priv->radar_store)
    {
        gtk_list_store_clear(priv->radar_store);
        double total_annual = 0.0;
        int hikes = 0;
        for (const auto& b : st.recurring_bills)
        {
            total_annual += b.annualized_cost;
            if (b.price_hiked) ++hikes;
            char status_buf[64];
            if (b.price_hiked)
                std::snprintf(status_buf, sizeof(status_buf), "⚠ Price Hike (+%.1f%%)", b.hike_pct);
            else
                std::snprintf(status_buf, sizeof(status_buf), "Steady (%dx)", b.occurrences);
            const char* color = b.price_hiked ? "#c62828" : "#2e7d32";

            GtkTreeIter it;
            gtk_list_store_append(priv->radar_store, &it);
            gtk_list_store_set(priv->radar_store, &it,
                               0, b.payee.c_str(),
                               1, b.category.c_str(),
                               2, cadence_label(b.cadence),
                               3, fmt_grouped_money(b.latest_amount).c_str(),
                               4, fmt_grouped_money(b.prev_amount).c_str(),
                               5, fmt_grouped_money(b.annualized_cost).c_str(),
                               6, fmt_epoch_iso(b.next_due_epoch).c_str(),
                               7, status_buf,
                               8, color,
                               -1);
        }
        if (priv->lbl_radar_summary)
        {
            char sbuf[256];
            std::snprintf(sbuf, sizeof(sbuf),
                          "Detected %zu recurring bills/subscriptions  •  Est. %s/mo (%s/yr)  •  %d price hike alert(s)",
                          st.recurring_bills.size(),
                          fmt_grouped_money(total_annual / 12.0).c_str(),
                          fmt_grouped_money(total_annual).c_str(),
                          hikes);
            gtk_label_set_text(priv->lbl_radar_summary, sbuf);
        }
    }

    // 4. Safe-to-Spend Calendar table
    if (priv->cal_store)
    {
        gtk_list_store_clear(priv->cal_store);
        for (const auto& ev : st.safe_proj.upcoming_events)
        {
            const char* color = (ev.projected_checking_after < 0.0) ? "#c62828" : "#1b5e20";
            GtkTreeIter it;
            gtk_list_store_append(priv->cal_store, &it);
            gtk_list_store_set(priv->cal_store, &it,
                               0, fmt_epoch_iso(ev.due_epoch).c_str(),
                               1, ev.days_from_now,
                               2, ev.payee.c_str(),
                               3, ev.category.c_str(),
                               4, fmt_grouped_money(ev.amount).c_str(),
                               5, fmt_grouped_money(ev.projected_checking_after).c_str(),
                               6, color,
                               -1);
        }
        if (priv->lbl_safe_summary)
        {
            char cbuf[256];
            std::snprintf(cbuf, sizeof(cbuf),
                          "Liquid Checking: %s  •  Safe 30d: %s  •  Safe 60d: %s  •  Safe 90d: %s  (90d Bills: %s)",
                          fmt_grouped_money(st.safe_proj.starting_checking).c_str(),
                          fmt_grouped_money(st.safe_proj.safe_30d).c_str(),
                          fmt_grouped_money(st.safe_proj.safe_60d).c_str(),
                          fmt_grouped_money(st.safe_proj.safe_90d).c_str(),
                          fmt_grouped_money(st.safe_proj.bills_90d).c_str());
            gtk_label_set_text(priv->lbl_safe_summary, cbuf);
        }
    }

    if (priv->sankey_area) gtk_widget_queue_draw(GTK_WIDGET(priv->sankey_area));
    if (priv->nw_area) gtk_widget_queue_draw(GTK_WIDGET(priv->nw_area));
    if (priv->safe_area) gtk_widget_queue_draw(GTK_WIDGET(priv->safe_area));
}

static gboolean
on_sankey_draw(GtkWidget* widget, cairo_t* cr, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageDashboardPrivate*>(user_data);
    if (!priv || !priv->state)
        return FALSE;

    GtkAllocation alloc;
    gtk_widget_get_allocation(widget, &alloc);
    const double w = alloc.width;
    const double h = alloc.height;
    if (w < 140 || h < 100)
        return FALSE;

    GtkStyleContext* sc = gtk_widget_get_style_context(widget);
    GdkRGBA fg;
    gtk_style_context_get_color(sc, GTK_STATE_FLAG_NORMAL, &fg);

    const auto& sk = priv->state->sankey;
    double total_right = 0.0;
    for (const auto& nd : sk.right_nodes)
        total_right += nd.amount;

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12.0);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.90);
    cairo_move_to(cr, 12.0, 20.0);
    cairo_show_text(cr, "Cashflow Sankey (Income -> Taxes / Expenses / Savings)");

    if (total_right <= 0.01 || sk.right_nodes.empty())
    {
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 11.5);
        cairo_move_to(cr, 16.0, h * 0.5);
        cairo_show_text(cr, "No income or expense transactions found in the selected period.");
        return FALSE;
    }

    const double pad_t = 34.0, pad_b = 14.0;
    const double avail_h = std::max(40.0, h - pad_t - pad_b);
    const double node_w = 18.0;
    const double left_x = 120.0;
    const double right_x = std::max(left_x + 120.0, w - 210.0);

    // Draw Left Income Node
    cairo_set_source_rgba(cr, 0.16, 0.48, 0.85, 0.92);
    cairo_rectangle(cr, left_x, pad_t, node_w, avail_h);
    cairo_fill(cr);

    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.90);
    cairo_set_font_size(cr, 11.5);
    cairo_move_to(cr, 10.0, pad_t + avail_h * 0.5 - 4.0);
    cairo_show_text(cr, "Total Income");
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_move_to(cr, 10.0, pad_t + avail_h * 0.5 + 12.0);
    cairo_show_text(cr, fmt_compact_money(sk.total_income).c_str());

    // Draw Right Nodes & Cubic Bezier Ribbons
    const double gap = 6.0;
    const double total_gaps = gap * static_cast<double>(sk.right_nodes.size() > 1 ? sk.right_nodes.size() - 1 : 0);
    const double usable_h = std::max(20.0, avail_h - total_gaps);

    double ly = pad_t;
    double ry = pad_t;
    const double mid_x = (left_x + node_w + right_x) * 0.5;

    static const double kExpColors[][3] = {
        {0.90, 0.58, 0.08}, {0.56, 0.30, 0.72}, {0.14, 0.63, 0.66},
        {0.82, 0.42, 0.18}, {0.38, 0.49, 0.62}, {0.65, 0.48, 0.25}
    };
    int exp_ci = 0;

    for (const auto& nd : sk.right_nodes)
    {
        const double frac = nd.amount / total_right;
        const double lh = frac * avail_h;
        const double rh = std::max(4.0, frac * usable_h);

        double r = 0.45, g = 0.55, b = 0.65;
        if (nd.group == 1)      { r = 0.84; g = 0.22; b = 0.22; } // Taxes
        else if (nd.group == 3) { r = 0.16; g = 0.68; b = 0.42; } // Savings
        else if (nd.group == 4) { r = 0.78; g = 0.16; b = 0.16; } // Deficit
        else
        {
            const auto& c = kExpColors[exp_ci++ % 6];
            r = c[0]; g = c[1]; b = c[2];
        }

        // Smooth Sankey ribbon
        cairo_new_path(cr);
        cairo_move_to(cr, left_x + node_w, ly);
        cairo_curve_to(cr, mid_x, ly, mid_x, ry, right_x, ry);
        cairo_line_to(cr, right_x, ry + rh);
        cairo_curve_to(cr, mid_x, ry + rh, mid_x, ly + lh, left_x + node_w, ly + lh);
        cairo_close_path(cr);
        cairo_set_source_rgba(cr, r, g, b, 0.34);
        cairo_fill(cr);

        // Right node bar
        cairo_set_source_rgba(cr, r, g, b, 0.92);
        cairo_rectangle(cr, right_x, ry, node_w, rh);
        cairo_fill(cr);

        // Label
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.90);
        cairo_set_font_size(cr, 11.0);
        std::string lbl = nd.label + "  " + fmt_compact_money(nd.amount);
        cairo_move_to(cr, right_x + node_w + 8.0, ry + rh * 0.5 + 4.0);
        cairo_show_text(cr, lbl.c_str());

        ly += lh;
        ry += rh + gap;
    }

    return FALSE;
}

static gboolean
on_nw_draw(GtkWidget* widget, cairo_t* cr, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageDashboardPrivate*>(user_data);
    if (!priv || !priv->state || priv->state->nw_trend.empty())
        return FALSE;

    GtkAllocation alloc;
    gtk_widget_get_allocation(widget, &alloc);
    const double w = alloc.width, h = alloc.height;
    if (w < 120 || h < 80) return FALSE;

    GtkStyleContext* sc = gtk_widget_get_style_context(widget);
    GdkRGBA fg;
    gtk_style_context_get_color(sc, GTK_STATE_FLAG_NORMAL, &fg);

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12.0);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.90);
    cairo_move_to(cr, 12.0, 20.0);
    cairo_show_text(cr, "12-Month Net Worth Trend");

    const auto& pts = priv->state->nw_trend;
    double min_v = pts[0].net_worth, max_v = pts[0].net_worth;
    for (const auto& p : pts)
    {
        min_v = std::min(min_v, p.net_worth);
        max_v = std::max(max_v, p.net_worth);
    }
    double span = std::max(1000.0, max_v - min_v);
    min_v -= span * 0.08;
    max_v += span * 0.08;

    const double pad_l = 74.0, pad_r = 16.0, pad_t = 32.0, pad_b = 26.0;
    const double pw = std::max(20.0, w - pad_l - pad_r);
    const double ph = std::max(20.0, h - pad_t - pad_b);
    const size_t n = pts.size();

    auto x_at = [&](size_t i) { return pad_l + (n > 1 ? pw * i / (n - 1) : pw * 0.5); };
    auto y_at = [&](double v) { return pad_t + ph * (1.0 - std::clamp((v - min_v) / (max_v - min_v), 0.0, 1.0)); };

    cairo_set_line_width(cr, 1.0);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 10.5);
    for (int g = 0; g <= 3; ++g)
    {
        double f = g / 3.0;
        double y = pad_t + ph * (1.0 - f);
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.12);
        cairo_move_to(cr, pad_l, y);
        cairo_line_to(cr, pad_l + pw, y);
        cairo_stroke(cr);

        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.75);
        std::string lbl = fmt_compact_money(min_v + (max_v - min_v) * f);
        cairo_move_to(cr, 6.0, y + 4.0);
        cairo_show_text(cr, lbl.c_str());
    }

    // Area fill
    cairo_new_path(cr);
    cairo_move_to(cr, x_at(0), pad_t + ph);
    for (size_t i = 0; i < n; ++i)
        cairo_line_to(cr, x_at(i), y_at(pts[i].net_worth));
    cairo_line_to(cr, x_at(n - 1), pad_t + ph);
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, 0.16, 0.56, 0.85, 0.18);
    cairo_fill(cr);

    // Line
    cairo_set_source_rgba(cr, 0.16, 0.52, 0.85, 0.95);
    cairo_set_line_width(cr, 2.2);
    for (size_t i = 0; i < n; ++i)
    {
        if (i == 0) cairo_move_to(cr, x_at(i), y_at(pts[i].net_worth));
        else cairo_line_to(cr, x_at(i), y_at(pts[i].net_worth));
    }
    cairo_stroke(cr);

    for (size_t i = 0; i < n; i += 3)
    {
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.78);
        cairo_move_to(cr, x_at(i) - 18.0, pad_t + ph + 16.0);
        cairo_show_text(cr, pts[i].label.c_str());
    }
    return FALSE;
}

static gboolean
on_safe_draw(GtkWidget* widget, cairo_t* cr, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageDashboardPrivate*>(user_data);
    if (!priv || !priv->state || priv->state->safe_proj.daily_balances.empty())
        return FALSE;

    GtkAllocation alloc;
    gtk_widget_get_allocation(widget, &alloc);
    const double w = alloc.width, h = alloc.height;
    if (w < 120 || h < 80) return FALSE;

    GtkStyleContext* sc = gtk_widget_get_style_context(widget);
    GdkRGBA fg;
    gtk_style_context_get_color(sc, GTK_STATE_FLAG_NORMAL, &fg);

    const auto& db = priv->state->safe_proj.daily_balances;
    double min_v = std::min(0.0, priv->state->safe_proj.min_projected_balance);
    double max_v = std::max(100.0, priv->state->safe_proj.starting_checking * 1.08);

    const double pad_l = 74.0, pad_r = 16.0, pad_t = 28.0, pad_b = 26.0;
    const double pw = std::max(20.0, w - pad_l - pad_r);
    const double ph = std::max(20.0, h - pad_t - pad_b);
    const size_t n = db.size();

    auto x_at = [&](size_t i) { return pad_l + (n > 1 ? pw * i / (n - 1) : 0.0); };
    auto y_at = [&](double v) { return pad_t + ph * (1.0 - std::clamp((v - min_v) / (max_v - min_v), 0.0, 1.0)); };

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12.0);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.90);
    cairo_move_to(cr, 12.0, 18.0);
    cairo_show_text(cr, "90-Day Safe-to-Spend Checking Balance Projection (Recurring Bills Only)");

    // $0 threshold line
    double y0 = y_at(0.0);
    cairo_set_source_rgba(cr, 0.85, 0.22, 0.22, 0.55);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, pad_l, y0);
    cairo_line_to(cr, pad_l + pw, y0);
    cairo_stroke(cr);

    // 30 / 60 / 90 day vertical guides
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 10.5);
    for (int d : {0, 30, 60, 90})
    {
        if (static_cast<size_t>(d) >= n) continue;
        double xd = x_at(static_cast<size_t>(d));
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.14);
        cairo_move_to(cr, xd, pad_t);
        cairo_line_to(cr, xd, pad_t + ph);
        cairo_stroke(cr);

        char lbl[16];
        std::snprintf(lbl, sizeof(lbl), "Day %d", d);
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.78);
        cairo_move_to(cr, xd - 14.0, pad_t + ph + 16.0);
        cairo_show_text(cr, lbl);
    }

    // Balance curve
    const bool dips_neg = priv->state->safe_proj.min_projected_balance < 0.0;
    cairo_set_source_rgba(cr, dips_neg ? 0.85 : 0.16, dips_neg ? 0.28 : 0.65, dips_neg ? 0.20 : 0.42, 0.95);
    cairo_set_line_width(cr, 2.2);
    for (size_t i = 0; i < n; ++i)
    {
        if (i == 0) cairo_move_to(cr, x_at(i), y_at(db[i]));
        else cairo_line_to(cr, x_at(i), y_at(db[i]));
    }
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.80);
    cairo_move_to(cr, 6.0, pad_t + 8.0);
    cairo_show_text(cr, fmt_compact_money(max_v).c_str());
    cairo_move_to(cr, 6.0, y0 + 4.0);
    cairo_show_text(cr, "$0");
    return FALSE;
}

static void
on_refresh_dashboard(GtkWidget*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageDashboardPrivate*>(user_data);
    load_book_data(priv);
    populate_ui_from_state(priv);
}

static void
on_open_owl_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageDashboardPrivate*>(user_data);
    if (!priv || !priv->owner_page) return;
    GtkWidget* win = gnc_plugin_page_get_window(GNC_PLUGIN_PAGE(priv->owner_page));
    if (win && GNC_IS_MAIN_WINDOW(win))
        gnc_main_window_open_page(GNC_MAIN_WINDOW(win), gnc_plugin_page_retirement_new());
}

static void
on_open_estate_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageDashboardPrivate*>(user_data);
    if (!priv || !priv->owner_page) return;
    GtkWidget* win = gnc_plugin_page_get_window(GNC_PLUGIN_PAGE(priv->owner_page));
    if (win && GNC_IS_MAIN_WINDOW(win))
        gnc_main_window_open_page(GNC_MAIN_WINDOW(win), gnc_plugin_page_estate_new());
}

} // anonymous namespace

static void gnc_plugin_page_dashboard_finalize(GObject* object);
static GtkWidget* gnc_plugin_page_dashboard_create_widget(GncPluginPage* plugin_page);
static void gnc_plugin_page_dashboard_destroy_widget(GncPluginPage* plugin_page);
static void gnc_plugin_page_dashboard_save_page(GncPluginPage* plugin_page, GKeyFile* key_file, const gchar* group_name);
static GncPluginPage* gnc_plugin_page_dashboard_recreate_page(GtkWidget* window, GKeyFile* key_file, const gchar* group_name);

G_DEFINE_TYPE_WITH_PRIVATE(GncPluginPageDashboard, gnc_plugin_page_dashboard, GNC_TYPE_PLUGIN_PAGE)

#define GNC_PLUGIN_PAGE_DASHBOARD_GET_PRIVATE(o) \
    ((GncPluginPageDashboardPrivate*)gnc_plugin_page_dashboard_get_instance_private((GncPluginPageDashboard*)(o)))

static void
show_dashboard_help_dialog(GtkWindow* parent)
{
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        _("Home Dashboard & Bill Radar — Help"), parent,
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

    add_help_tab(_("Overview & Sankey"),
        "HOME DASHBOARD & CASHFLOW SANKEY — GUIDE\n"
        "============================================================\n\n"
        "TOP KPI CARDS\n"
        "  • Net Worth: Total Assets minus Liabilities with your trailing 12-month\n"
        "    change.\n"
        "  • Safe-to-Spend (30d): Liquid checking balance minus detected recurring\n"
        "    bills due within the next 30 days.\n"
        "  • Period Net Cashflow: Total Income minus Taxes and Expenses for the\n"
        "    selected Cashflow Period, plus your net savings rate.\n"
        "  • Owl Retirement & Estate Readiness: Live summaries pulled from your\n"
        "    saved Owl Retirement Planner and Estate Continuity Tracker.\n\n"
        "OVERVIEW & CASHFLOW SANKEY TAB\n"
        "  • Cashflow Period Selector: Switch between Last 30 Days, Last 90 Days,\n"
        "    Last 12 Months, or Year-to-Date.\n"
        "  • Cashflow Sankey: Traces Total Income into Taxes, your top 6 Expense\n"
        "    categories (plus Other Expenses), and Net Savings (or Deficit).\n"
        "  • 12-Month Net Worth Trend: Tracks month-end net worth over the past\n"
        "    12 months from your live GnuCash ledger.\n"
        "  • Month-over-Month Spending Variance: Compares current-month category\n"
        "    spending against last month and your trailing 3-month average.\n"
        "  • Press F1 anytime while on this tab to reopen this Help window.\n");

    add_help_tab(_("Bill Radar & Safe-to-Spend"),
        "SUBSCRIPTION RADAR & 90-DAY SAFE-TO-SPEND CALENDAR\n"
        "============================================================\n\n"
        "SUBSCRIPTION & BILL RADAR TAB\n"
        "  • Automatically scans the last 18 months of expense splits, normalizes\n"
        "    raw bank strings (stripping POS/DEBIT/ACH prefixes and store IDs),\n"
        "    and detects Weekly, Bi-Weekly, Monthly, Quarterly, and Annual bills.\n"
        "  • Irregular store visits (high amount variance or inconsistent dates)\n"
        "    and cancelled subscriptions are filtered out automatically.\n"
        "  • Price Hike Alerts: Any recurring bill whose latest charge increased\n"
        "    by at least 3% and $1.00 over the previous cycle is flagged in red\n"
        "    and sorted to the top of the table.\n\n"
        "SAFE-TO-SPEND CALENDAR (90D) TAB\n"
        "  • Projects your liquid checking balance forward 90 days against every\n"
        "    upcoming detected recurring bill.\n"
        "  • Shows 30-day, 60-day, and 90-day Safe-to-Spend headroom so you can\n"
        "    spot cashflow dips before bills hit.\n"
        "  • Click 'Refresh from Book' after importing new QFX transactions to\n"
        "    recompute all charts and tables.\n");

    gtk_widget_show_all(dlg);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

static void
on_dashboard_help_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageDashboardPrivate*>(user_data);
    GtkWidget* top = (priv && priv->root_widget) ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    show_dashboard_help_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
}

static void
on_dashboard_f1_help(GncPluginPage* page)
{
    auto* priv = GNC_PLUGIN_PAGE_DASHBOARD_GET_PRIVATE(GNC_PLUGIN_PAGE_DASHBOARD(page));
    GtkWidget* top = (priv && priv->root_widget) ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    show_dashboard_help_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
}

static void
gnc_plugin_page_dashboard_class_init(GncPluginPageDashboardClass* klass)
{
    GObjectClass* object_class = G_OBJECT_CLASS(klass);
    GncPluginPageClass* gnc_plugin_class = GNC_PLUGIN_PAGE_CLASS(klass);

    object_class->finalize = gnc_plugin_page_dashboard_finalize;

    gnc_plugin_class->tab_icon = GNC_ICON_BUDGET;
    gnc_plugin_class->plugin_name = GNC_PLUGIN_PAGE_DASHBOARD_NAME;
    gnc_plugin_class->create_widget = gnc_plugin_page_dashboard_create_widget;
    gnc_plugin_class->destroy_widget = gnc_plugin_page_dashboard_destroy_widget;
    gnc_plugin_class->save_page = gnc_plugin_page_dashboard_save_page;
    gnc_plugin_class->recreate_page = gnc_plugin_page_dashboard_recreate_page;
}

static void
gnc_plugin_page_dashboard_init(GncPluginPageDashboard* page)
{
    auto* priv = GNC_PLUGIN_PAGE_DASHBOARD_GET_PRIVATE(page);
    priv->owner_page = page;
    priv->state = new DashboardPageState();
    gnc_plugin_page_add_book(GNC_PLUGIN_PAGE(page), gnc_get_current_book());
}

static void
gnc_plugin_page_dashboard_finalize(GObject* object)
{
    g_return_if_fail(GNC_IS_PLUGIN_PAGE_DASHBOARD(object));
    auto* page = GNC_PLUGIN_PAGE_DASHBOARD(object);
    auto* priv = GNC_PLUGIN_PAGE_DASHBOARD_GET_PRIVATE(page);
    delete priv->state;
    priv->state = nullptr;
    G_OBJECT_CLASS(gnc_plugin_page_dashboard_parent_class)->finalize(object);
}

static GtkWidget*
gnc_plugin_page_dashboard_create_widget(GncPluginPage* plugin_page)
{
    auto* page = GNC_PLUGIN_PAGE_DASHBOARD(plugin_page);
    auto* priv = GNC_PLUGIN_PAGE_DASHBOARD_GET_PRIVATE(page);
    if (priv->root_widget)
        return priv->root_widget;

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(root), 8);
    priv->root_widget = root;

    // Top bar
    GtkWidget* tbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* title = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(title), _("<b>Home Dashboard &amp; Bill Radar</b>"));
    gtk_box_pack_start(GTK_BOX(tbar), title, FALSE, FALSE, 4);

    gtk_box_pack_start(GTK_BOX(tbar), gtk_label_new(_("Cashflow Period:")), FALSE, FALSE, 4);
    priv->combo_period = GTK_COMBO_BOX_TEXT(gtk_combo_box_text_new());
    gtk_combo_box_text_append_text(priv->combo_period, _("Last 30 Days"));
    gtk_combo_box_text_append_text(priv->combo_period, _("Last 90 Days"));
    gtk_combo_box_text_append_text(priv->combo_period, _("Last 12 Months"));
    gtk_combo_box_text_append_text(priv->combo_period, _("Year-to-Date"));
    gtk_combo_box_set_active(GTK_COMBO_BOX(priv->combo_period), 2);
    g_signal_connect(priv->combo_period, "changed", G_CALLBACK(on_refresh_dashboard), priv);
    gtk_box_pack_start(GTK_BOX(tbar), GTK_WIDGET(priv->combo_period), FALSE, FALSE, 0);

    GtkWidget* btn_help = gtk_button_new_with_label(_("Help (F1)"));
    g_signal_connect(btn_help, "clicked", G_CALLBACK(on_dashboard_help_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_help, FALSE, FALSE, 0);

    GtkWidget* btn_refresh = gtk_button_new_with_label(_("Refresh from Book"));
    gtk_style_context_add_class(gtk_widget_get_style_context(btn_refresh), "suggested-action");
    g_signal_connect(btn_refresh, "clicked", G_CALLBACK(on_refresh_dashboard), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_refresh, FALSE, FALSE, 0);


    GtkWidget* btn_estate = gtk_button_new_with_label(_("Open Estate Tracker"));
    g_signal_connect(btn_estate, "clicked", G_CALLBACK(on_open_estate_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_estate, FALSE, FALSE, 0);

    GtkWidget* btn_owl = gtk_button_new_with_label(_("Open Owl Retirement"));
    g_signal_connect(btn_owl, "clicked", G_CALLBACK(on_open_owl_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_owl, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(root), tbar, FALSE, FALSE, 0);

    // KPI Cards row
    GtkWidget* kpi_grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(kpi_grid), 6);
    gtk_grid_set_column_homogeneous(GTK_GRID(kpi_grid), TRUE);
    gtk_grid_attach(GTK_GRID(kpi_grid), make_kpi_card(_("Net Worth"), &priv->lbl_kpi_nw), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(kpi_grid), make_kpi_card(_("Safe-to-Spend (30d)"), &priv->lbl_kpi_safe30), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(kpi_grid), make_kpi_card(_("Period Net Cashflow"), &priv->lbl_kpi_cashflow), 2, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(kpi_grid), make_kpi_card(_("Owl Retirement"), &priv->lbl_kpi_owl), 3, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(kpi_grid), make_kpi_card(_("Estate Readiness"), &priv->lbl_kpi_estate), 4, 0, 1, 1);
    gtk_box_pack_start(GTK_BOX(root), kpi_grid, FALSE, FALSE, 2);

    // Notebook
    GtkWidget* nb = gtk_notebook_new();
    gtk_box_pack_start(GTK_BOX(root), nb, TRUE, TRUE, 0);

    // Tab 1: Overview, Cashflow Sankey, Net Worth Trend & MoM Variance
    GtkWidget* tab_ov = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_ov), 6);

    GtkWidget* charts_paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    priv->sankey_area = GTK_DRAWING_AREA(gtk_drawing_area_new());
    gtk_widget_set_size_request(GTK_WIDGET(priv->sankey_area), 420, 230);
    g_signal_connect(priv->sankey_area, "draw", G_CALLBACK(on_sankey_draw), priv);

    priv->nw_area = GTK_DRAWING_AREA(gtk_drawing_area_new());
    gtk_widget_set_size_request(GTK_WIDGET(priv->nw_area), 320, 230);
    g_signal_connect(priv->nw_area, "draw", G_CALLBACK(on_nw_draw), priv);

    gtk_paned_pack1(GTK_PANED(charts_paned), GTK_WIDGET(priv->sankey_area), TRUE, FALSE);
    gtk_paned_pack2(GTK_PANED(charts_paned), GTK_WIDGET(priv->nw_area), TRUE, FALSE);
    gtk_box_pack_start(GTK_BOX(tab_ov), charts_paned, TRUE, TRUE, 0);

    GtkWidget* lbl_var = gtk_label_new(_("Month-over-Month Spending Variance (Current Month vs. Prior Month & 3-Mo Avg)"));
    gtk_widget_set_halign(lbl_var, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(lbl_var), "gnc-class-strong");
    gtk_box_pack_start(GTK_BOX(tab_ov), lbl_var, FALSE, FALSE, 2);

    priv->var_store = gtk_list_store_new(7, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                         G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* var_tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(priv->var_store));
    const char* var_titles[] = {"Category", "This Month", "Last Month", "3-Mo Avg", "Delta ($)", "Change (%)"};
    for (int c = 0; c < 6; ++c)
    {
        GtkCellRenderer* r = gtk_cell_renderer_text_new();
        g_object_set(r, "xalign", (c >= 1) ? 1.0f : 0.0f, nullptr);
        GtkTreeViewColumn* col = (c >= 4)
            ? gtk_tree_view_column_new_with_attributes(var_titles[c], r, "text", c, "foreground", 6, nullptr)
            : gtk_tree_view_column_new_with_attributes(var_titles[c], r, "text", c, nullptr);
        if (c == 0) gtk_tree_view_column_set_expand(col, TRUE);
        gtk_tree_view_column_set_resizable(col, TRUE);
        gtk_tree_view_column_set_sort_column_id(col, c);
        gtk_tree_view_append_column(GTK_TREE_VIEW(var_tv), col);
    }
    GtkWidget* var_sw = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(var_sw), 150);
    gtk_container_add(GTK_CONTAINER(var_sw), var_tv);
    gtk_box_pack_start(GTK_BOX(tab_ov), var_sw, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_ov, gtk_label_new(_("Overview & Cashflow Sankey")));

    // Tab 2: Subscription & Recurring Bill Radar
    GtkWidget* tab_rad = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_rad), 8);
    priv->lbl_radar_summary = GTK_LABEL(gtk_label_new(""));
    gtk_widget_set_halign(GTK_WIDGET(priv->lbl_radar_summary), GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(GTK_WIDGET(priv->lbl_radar_summary)), "gnc-class-strong");
    gtk_box_pack_start(GTK_BOX(tab_rad), GTK_WIDGET(priv->lbl_radar_summary), FALSE, FALSE, 2);

    priv->radar_store = gtk_list_store_new(9, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                           G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                           G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* rad_tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(priv->radar_store));
    const char* rad_titles[] = {"Payee", "Category", "Cadence", "Latest", "Previous", "Annualized", "Next Due", "Status"};
    for (int c = 0; c < 8; ++c)
    {
        GtkCellRenderer* r = gtk_cell_renderer_text_new();
        g_object_set(r, "xalign", (c >= 3 && c <= 5) ? 1.0f : 0.0f, nullptr);
        GtkTreeViewColumn* col = (c == 7)
            ? gtk_tree_view_column_new_with_attributes(rad_titles[c], r, "text", c, "foreground", 8, nullptr)
            : gtk_tree_view_column_new_with_attributes(rad_titles[c], r, "text", c, nullptr);
        if (c == 0) gtk_tree_view_column_set_expand(col, TRUE);
        gtk_tree_view_column_set_resizable(col, TRUE);
        gtk_tree_view_column_set_sort_column_id(col, c);
        gtk_tree_view_append_column(GTK_TREE_VIEW(rad_tv), col);
    }
    GtkWidget* rad_sw = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(rad_sw), rad_tv);
    gtk_box_pack_start(GTK_BOX(tab_rad), rad_sw, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_rad, gtk_label_new(_("Subscription & Bill Radar")));

    // Tab 3: Safe-to-Spend Calendar (30 / 60 / 90 Days)
    GtkWidget* tab_cal = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_cal), 8);
    priv->lbl_safe_summary = GTK_LABEL(gtk_label_new(""));
    gtk_widget_set_halign(GTK_WIDGET(priv->lbl_safe_summary), GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(GTK_WIDGET(priv->lbl_safe_summary)), "gnc-class-strong");
    gtk_box_pack_start(GTK_BOX(tab_cal), GTK_WIDGET(priv->lbl_safe_summary), FALSE, FALSE, 2);

    priv->safe_area = GTK_DRAWING_AREA(gtk_drawing_area_new());
    gtk_widget_set_size_request(GTK_WIDGET(priv->safe_area), 400, 190);
    g_signal_connect(priv->safe_area, "draw", G_CALLBACK(on_safe_draw), priv);
    gtk_box_pack_start(GTK_BOX(tab_cal), GTK_WIDGET(priv->safe_area), FALSE, TRUE, 0);

    priv->cal_store = gtk_list_store_new(7, G_TYPE_STRING, G_TYPE_INT, G_TYPE_STRING,
                                         G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* cal_tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(priv->cal_store));
    const char* cal_titles[] = {"Due Date", "In Days", "Payee", "Category", "Est. Amount", "Projected Checking"};
    for (int c = 0; c < 6; ++c)
    {
        GtkCellRenderer* r = gtk_cell_renderer_text_new();
        g_object_set(r, "xalign", (c == 1 || c >= 4) ? 1.0f : 0.0f, nullptr);
        GtkTreeViewColumn* col = (c == 5)
            ? gtk_tree_view_column_new_with_attributes(cal_titles[c], r, "text", c, "foreground", 6, nullptr)
            : gtk_tree_view_column_new_with_attributes(cal_titles[c], r, "text", c, nullptr);
        if (c == 2) gtk_tree_view_column_set_expand(col, TRUE);
        gtk_tree_view_column_set_resizable(col, TRUE);
        gtk_tree_view_column_set_sort_column_id(col, c);
        gtk_tree_view_append_column(GTK_TREE_VIEW(cal_tv), col);
    }
    GtkWidget* cal_sw = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(cal_sw), cal_tv);
    gtk_box_pack_start(GTK_BOX(tab_cal), cal_sw, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_cal, gtk_label_new(_("Safe-to-Spend Calendar (90d)")));

    g_object_set_data(G_OBJECT(plugin_page), "gnc-page-help-fn",
                      reinterpret_cast<gpointer>(on_dashboard_f1_help));
    gtk_widget_show_all(root);
    load_book_data(priv);

    populate_ui_from_state(priv);
    return root;
}

static void
gnc_plugin_page_dashboard_save_page(GncPluginPage*, GKeyFile*, const gchar*)
{
}

static GncPluginPage*
gnc_plugin_page_dashboard_recreate_page(GtkWidget*, GKeyFile*, const gchar*)
{
    return gnc_plugin_page_dashboard_new();
}

static void
gnc_plugin_page_dashboard_destroy_widget(GncPluginPage* plugin_page)
{
    auto* page = GNC_PLUGIN_PAGE_DASHBOARD(plugin_page);
    auto* priv = GNC_PLUGIN_PAGE_DASHBOARD_GET_PRIVATE(page);
    if (priv->root_widget)
    {
        if (priv->var_store) g_object_unref(priv->var_store);
        if (priv->radar_store) g_object_unref(priv->radar_store);
        if (priv->cal_store) g_object_unref(priv->cal_store);
        priv->var_store = nullptr;
        priv->radar_store = nullptr;
        priv->cal_store = nullptr;
        priv->sankey_area = nullptr;
        priv->nw_area = nullptr;
        priv->safe_area = nullptr;
        priv->root_widget = nullptr;
    }
}

extern "C" GncPluginPage*
gnc_plugin_page_dashboard_new(void)
{
    auto* page = GNC_PLUGIN_PAGE_DASHBOARD(g_object_new(GNC_TYPE_PLUGIN_PAGE_DASHBOARD, nullptr));
    g_object_set(G_OBJECT(page), "page-name", _("Home Dashboard"), nullptr);
    return GNC_PLUGIN_PAGE(page);
}
