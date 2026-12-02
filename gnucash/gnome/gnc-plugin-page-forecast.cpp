/********************************************************************
 * gnc-plugin-page-forecast.cpp -- Net Worth & Cashflow Forecasting *
 * ("What-If" Scenario Sandbox) page for GnuCash.                   *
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
#include "gnc-filepath-utils.h"
#include "gnc-forecast-engine.hpp"
#include "gnc-icons.h"
#include "gnc-main-window.h"
#include "gnc-plugin-page-forecast.h"
#include "gnc-session.h"
#include "gnc-ui-util.h"

using namespace gnc::forecast;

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
    if (av >= 1e4)
    {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s$%.0fk", sign, av / 1e3);
        return buf;
    }
    return fmt_grouped_money(v);
}

struct ForecastPageState
{
    int start_year = 2026;
    int start_month = 12;
    int horizon_months = 60;
    ForecastBaseline baseline;
    std::vector<LifeEvent> events;
    ForecastComparison result;
};

struct GncPluginPageForecastPrivate
{
    GncPluginPageForecast* owner_page = nullptr;
    GtkWidget* root_widget = nullptr;
    GtkComboBoxText* combo_horizon = nullptr;

    // 5 KPI Cards
    GtkLabel* lbl_kpi_base_nw = nullptr;
    GtkLabel* lbl_kpi_scen_nw = nullptr;
    GtkLabel* lbl_kpi_min_cash = nullptr;
    GtkLabel* lbl_kpi_invest = nullptr;
    GtkLabel* lbl_kpi_surplus = nullptr;

    // Tab 1: Trajectory Chart
    GtkDrawingArea* chart_area = nullptr;
    GtkLabel* lbl_chart_summary = nullptr;

    // Tab 2: What-If Events
    GtkTreeView* events_view = nullptr;
    GtkListStore* events_store = nullptr;

    // Tab 3: Monthly Projection Table
    GtkListStore* proj_store = nullptr;

    ForecastPageState* state = nullptr;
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
load_events_from_disk(ForecastPageState* st)
{
    if (!st) return;
    gchar* path = gnc_build_userdata_path("forecast-events.json");
    if (!path) return;
    gchar* contents = nullptr;
    gsize len = 0;
    if (g_file_get_contents(path, &contents, &len, nullptr) && contents)
    {
        st->events = deserialize_events_json(std::string(contents, len));
        g_free(contents);
    }
    g_free(path);
}

static void
save_events_to_disk(const ForecastPageState* st)
{
    if (!st) return;
    gchar* path = gnc_build_userdata_path("forecast-events.json");
    if (!path) return;
    std::string json = serialize_events_json(st->events);
    g_file_set_contents(path, json.c_str(), static_cast<gssize>(json.size()), nullptr);
    g_free(path);
}

static void
load_baseline_from_book(ForecastPageState* st)
{
    if (!st) return;
    st->baseline.starting_cash = 0.0;
    st->baseline.starting_investments = 0.0;
    st->baseline.starting_debt = 0.0;

    QofBook* book = gnc_get_current_book();
    if (!book) return;
    Account* root = gnc_book_get_root_account(book);
    if (!root) return;

    const gnc_commodity* def_curr = gnc_default_currency();
    const int64_t now_ep = static_cast<int64_t>(std::time(nullptr));
    const int64_t lookback_6m = now_ep - static_cast<int64_t>(183) * 86400;

    double inc_6m = 0.0;
    double exp_6m = 0.0;

    GList* all_accts = gnc_account_get_descendants_sorted(root);
    for (GList* n = all_accts; n; n = n->next)
    {
        Account* a = GNC_ACCOUNT(n->data);
        if (!a) continue;
        const GNCAccountType t = xaccAccountGetType(a);
        const bool is_leaf = (gnc_account_n_children(a) == 0);

        if (is_leaf || !xaccAccountGetPlaceholder(a))
        {
            double bal = gnc_numeric_to_double(
                xaccAccountGetBalanceInCurrency(a, def_curr, FALSE));
            if (t == ACCT_TYPE_BANK || t == ACCT_TYPE_CASH)
                st->baseline.starting_cash += bal;
            else if (t == ACCT_TYPE_STOCK || t == ACCT_TYPE_MUTUAL ||
                     t == ACCT_TYPE_ASSET || t == ACCT_TYPE_RECEIVABLE)
                st->baseline.starting_investments += bal;
            else if (t == ACCT_TYPE_CREDIT || t == ACCT_TYPE_LIABILITY ||
                     t == ACCT_TYPE_PAYABLE)
                st->baseline.starting_debt += std::abs(bal);
        }

        if (t == ACCT_TYPE_INCOME || t == ACCT_TYPE_EXPENSE)
        {
            const bool is_inc = (t == ACCT_TYPE_INCOME);
            for (GList* sl = xaccAccountGetSplitList(a); sl; sl = sl->next)
            {
                Split* sp = GNC_SPLIT(sl->data);
                Transaction* tr = xaccSplitGetParent(sp);
                if (!tr) continue;
                int64_t ep = static_cast<int64_t>(xaccTransGetDate(tr));
                if (ep < lookback_6m || ep > now_ep)
                    continue;
                double val = gnc_numeric_to_double(xaccSplitGetValue(sp));
                if (is_inc)
                    inc_6m += -val;
                else
                    exp_6m += val;
            }
        }
    }
    g_list_free(all_accts);

    st->baseline.monthly_income = std::max(0.0, std::round(inc_6m / 6.0));
    st->baseline.monthly_expenses = std::max(0.0, std::round(exp_6m / 6.0));
}

static void
recompute_forecast(ForecastPageState* st)
{
    if (!st) return;
    st->result = run_forecast(
        st->baseline, st->events, st->start_year, st->start_month, st->horizon_months);
}

static gboolean
on_draw_trajectory(GtkWidget* widget, cairo_t* cr, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageForecastPrivate*>(user_data);
    const int w = gtk_widget_get_allocated_width(widget);
    const int h = gtk_widget_get_allocated_height(widget);

    cairo_set_source_rgb(cr, 0.99, 0.99, 1.0);
    cairo_paint(cr);

    if (!priv || !priv->state || priv->state->result.points.size() < 2)
        return FALSE;

    const auto& pts = priv->state->result.points;
    double min_v = 0.0, max_v = 0.0;
    for (const auto& p : pts)
    {
        min_v = std::min({min_v, p.baseline_net_worth, p.scenario_net_worth, p.scenario_cash});
        max_v = std::max({max_v, p.baseline_net_worth, p.scenario_net_worth, p.scenario_cash});
    }
    if (std::abs(max_v - min_v) < 100.0)
        max_v = min_v + 1000.0;
    const double pad = (max_v - min_v) * 0.08;
    min_v -= pad;
    max_v += pad;

    const double ml = 80.0, mr = 24.0, mt = 32.0, mb = 36.0;
    const double pw = std::max(60.0, w - ml - mr);
    const double ph = std::max(60.0, h - mt - mb);
    const size_t n = pts.size();

    auto x_of = [&](size_t idx) {
        return ml + pw * (static_cast<double>(idx) / static_cast<double>(n - 1));
    };
    auto y_of = [&](double val) {
        return mt + ph * (1.0 - (val - min_v) / (max_v - min_v));
    };

    // Gridlines + Y labels
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 10.0);
    for (int g = 0; g <= 4; ++g)
    {
        double frac = static_cast<double>(g) / 4.0;
        double val = min_v + (max_v - min_v) * frac;
        double y = y_of(val);
        cairo_set_source_rgb(cr, 0.90, 0.92, 0.94);
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, ml, y);
        cairo_line_to(cr, ml + pw, y);
        cairo_stroke(cr);

        cairo_set_source_rgb(cr, 0.40, 0.44, 0.48);
        std::string lbl = fmt_compact_money(val);
        cairo_move_to(cr, 8.0, y + 3.5);
        cairo_show_text(cr, lbl.c_str());
    }

    // Zero line if visible
    if (min_v < 0.0 && max_v > 0.0)
    {
        double zy = y_of(0.0);
        cairo_set_source_rgb(cr, 0.65, 0.30, 0.30);
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, ml, zy);
        cairo_line_to(cr, ml + pw, zy);
        cairo_stroke(cr);
    }

    // X labels
    const size_t step = std::max<size_t>(1, (n - 1) / 6);
    for (size_t i = 0; i < n; i += step)
    {
        cairo_set_source_rgb(cr, 0.40, 0.44, 0.48);
        cairo_move_to(cr, x_of(i) - 18.0, mt + ph + 18.0);
        cairo_show_text(cr, pts[i].label.c_str());
    }

    // 1. Baseline Net Worth (dashed slate-blue)
    cairo_save(cr);
    double dashes[] = {6.0, 4.0};
    cairo_set_dash(cr, dashes, 2, 0.0);
    cairo_set_source_rgb(cr, 0.32, 0.46, 0.72);
    cairo_set_line_width(cr, 2.0);
    for (size_t i = 0; i < n; ++i)
    {
        if (i == 0) cairo_move_to(cr, x_of(i), y_of(pts[i].baseline_net_worth));
        else cairo_line_to(cr, x_of(i), y_of(pts[i].baseline_net_worth));
    }
    cairo_stroke(cr);
    cairo_restore(cr);

    // 2. Scenario Cash (amber)
    cairo_set_source_rgb(cr, 0.85, 0.55, 0.16);
    cairo_set_line_width(cr, 1.8);
    for (size_t i = 0; i < n; ++i)
    {
        if (i == 0) cairo_move_to(cr, x_of(i), y_of(pts[i].scenario_cash));
        else cairo_line_to(cr, x_of(i), y_of(pts[i].scenario_cash));
    }
    cairo_stroke(cr);

    // 3. Scenario Net Worth (solid teal)
    cairo_set_source_rgb(cr, 0.11, 0.60, 0.48);
    cairo_set_line_width(cr, 2.6);
    for (size_t i = 0; i < n; ++i)
    {
        if (i == 0) cairo_move_to(cr, x_of(i), y_of(pts[i].scenario_net_worth));
        else cairo_line_to(cr, x_of(i), y_of(pts[i].scenario_net_worth));
    }
    cairo_stroke(cr);

    // Legend at top
    cairo_set_font_size(cr, 11.0);
    double lx = ml;
    auto draw_leg = [&](double r, double g, double b, const char* txt) {
        cairo_set_source_rgb(cr, r, g, b);
        cairo_rectangle(cr, lx, 10.0, 12.0, 8.0);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.18, 0.20, 0.24);
        cairo_move_to(cr, lx + 16.0, 18.0);
        cairo_show_text(cr, txt);
        lx += 165.0;
    };
    draw_leg(0.32, 0.46, 0.72, "Baseline Net Worth");
    draw_leg(0.11, 0.60, 0.48, "Scenario Net Worth");
    draw_leg(0.85, 0.55, 0.16, "Scenario Liquid Cash");

    return FALSE;
}

static void
populate_ui_from_state(GncPluginPageForecastPrivate* priv)
{
    if (!priv || !priv->state) return;
    const auto& r = priv->state->result;
    const auto& b = priv->state->baseline;

    if (priv->lbl_kpi_base_nw)
        gtk_label_set_text(priv->lbl_kpi_base_nw, fmt_grouped_money(r.end_baseline_nw).c_str());

    if (priv->lbl_kpi_scen_nw)
    {
        std::string txt = fmt_grouped_money(r.end_scenario_nw) +
                          " (" + fmt_signed_money(r.end_delta_nw) + ")";
        gtk_label_set_text(priv->lbl_kpi_scen_nw, txt.c_str());
    }

    if (priv->lbl_kpi_min_cash)
    {
        std::string txt = fmt_grouped_money(r.min_scenario_cash) +
                          " (" + r.min_cash_month_label + ")";
        if (r.first_negative_cash_month >= 0)
            txt += " [CRUNCH]";
        gtk_label_set_text(priv->lbl_kpi_min_cash, txt.c_str());
    }

    if (priv->lbl_kpi_invest)
        gtk_label_set_text(priv->lbl_kpi_invest, fmt_grouped_money(r.end_scenario_investments).c_str());

    if (priv->lbl_kpi_surplus)
    {
        double sur = b.monthly_income - b.monthly_expenses;
        std::string txt = fmt_signed_money(sur) + "/mo";
        gtk_label_set_text(priv->lbl_kpi_surplus, txt.c_str());
    }

    if (priv->lbl_chart_summary)
    {
        char buf[192];
        std::snprintf(buf, sizeof(buf),
                      "Start Cash: %s  |  Investments: %s  |  Debt: %s  |  Horizon: %d mo  |  Active What-Ifs: %zu",
                      fmt_grouped_money(b.starting_cash).c_str(),
                      fmt_grouped_money(b.starting_investments).c_str(),
                      fmt_grouped_money(b.starting_debt).c_str(),
                      r.horizon_months,
                      static_cast<size_t>(std::count_if(priv->state->events.begin(), priv->state->events.end(),
                                                        [](const LifeEvent& e) { return e.enabled; })));
        gtk_label_set_text(priv->lbl_chart_summary, buf);
    }

    if (priv->chart_area)
        gtk_widget_queue_draw(GTK_WIDGET(priv->chart_area));

    if (priv->events_store)
    {
        gtk_list_store_clear(priv->events_store);
        for (size_t i = 0; i < priv->state->events.size(); ++i)
        {
            const auto& ev = priv->state->events[i];
            GtkTreeIter iter;
            gtk_list_store_append(priv->events_store, &iter);
            std::string dur = (ev.type == LifeEventType::OneTimeExpense || ev.type == LifeEventType::OneTimeIncome)
                                  ? "One-Time"
                                  : (ev.duration_months <= 0 ? "Ongoing" : (std::to_string(ev.duration_months) + " mo"));
            gtk_list_store_set(priv->events_store, &iter,
                               0, static_cast<gint>(i),
                               1, ev.enabled ? "ON" : "OFF",
                               2, ev.name.c_str(),
                               3, event_type_label(ev.type),
                               4, fmt_grouped_money(ev.amount).c_str(),
                               5, ("+" + std::to_string(ev.start_month_offset) + " mo").c_str(),
                               6, dur.c_str(),
                               7, funding_source_label(ev.funding),
                               -1);
        }
    }

    if (priv->proj_store)
    {
        gtk_list_store_clear(priv->proj_store);
        for (const auto& p : r.points)
        {
            GtkTreeIter iter;
            gtk_list_store_append(priv->proj_store, &iter);
            gtk_list_store_set(priv->proj_store, &iter,
                               0, p.label.c_str(),
                               1, fmt_grouped_money(p.baseline_net_worth).c_str(),
                               2, fmt_grouped_money(p.scenario_net_worth).c_str(),
                               3, fmt_signed_money(p.delta_net_worth).c_str(),
                               4, fmt_grouped_money(p.scenario_cash).c_str(),
                               5, fmt_grouped_money(p.scenario_investments).c_str(),
                               6, fmt_grouped_money(p.scenario_debt).c_str(),
                               7, fmt_signed_money(p.scenario_monthly_cashflow).c_str(),
                               -1);
        }
    }
}

static bool
run_event_dialog(GtkWindow* parent, LifeEvent& ev, bool is_new)
{
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        is_new ? _("Add What-If Life Event") : _("Edit What-If Life Event"),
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

    GtkWidget* chk_en = gtk_check_button_new_with_label(_("Enabled in Scenario"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_en), ev.enabled);

    GtkWidget* ent_name = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(ent_name), ev.name.c_str());
    gtk_widget_set_size_request(ent_name, 260, -1);

    GtkWidget* cmb_type = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_type), _("One-Time Expense (e.g. Car, Roof)"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_type), _("One-Time Income (e.g. Bonus, Sale)"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_type), _("Monthly Expense Delta (+/- $/mo)"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_type), _("Monthly Income Delta (+/- $/mo)"));
    gtk_combo_box_set_active(GTK_COMBO_BOX(cmb_type), static_cast<int>(ev.type));

    GtkWidget* sp_amt = gtk_spin_button_new_with_range(-1000000.0, 10000000.0, 100.0);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp_amt), ev.amount);

    GtkWidget* sp_start = gtk_spin_button_new_with_range(0, 240, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp_start), ev.start_month_offset);

    GtkWidget* sp_dur = gtk_spin_button_new_with_range(0, 240, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp_dur), ev.duration_months);

    GtkWidget* cmb_fund = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_fund), _("Cash / Checking"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_fund), _("Investments"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_fund), _("New Debt / Loan"));
    gtk_combo_box_set_active(GTK_COMBO_BOX(cmb_fund), static_cast<int>(ev.funding));

    auto attach = [&](int r, const char* lbl, GtkWidget* w) {
        GtkWidget* l = gtk_label_new(lbl);
        gtk_widget_set_halign(l, GTK_ALIGN_START);
        gtk_grid_attach(GTK_GRID(grid), l, 0, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), w, 1, r, 1, 1);
    };
    gtk_grid_attach(GTK_GRID(grid), chk_en, 0, 0, 2, 1);
    attach(1, _("Event Name:"), ent_name);
    attach(2, _("Event Type:"), cmb_type);
    attach(3, _("Amount ($):"), sp_amt);
    attach(4, _("Start Month Offset (0=now):"), sp_start);
    attach(5, _("Duration (months, 0=ongoing):"), sp_dur);
    attach(6, _("Funding / Target Account:"), cmb_fund);

    gtk_widget_show_all(dlg);
    bool ok = (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK);
    if (ok)
    {
        ev.enabled = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk_en));
        ev.name = gtk_entry_get_text(GTK_ENTRY(ent_name));
        int tp = gtk_combo_box_get_active(GTK_COMBO_BOX(cmb_type));
        ev.type = (tp >= 0 && tp <= 3) ? static_cast<LifeEventType>(tp) : LifeEventType::OneTimeExpense;
        ev.amount = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_amt));
        ev.start_month_offset = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(sp_start));
        ev.duration_months = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(sp_dur));
        int fn = gtk_combo_box_get_active(GTK_COMBO_BOX(cmb_fund));
        ev.funding = (fn >= 0 && fn <= 2) ? static_cast<FundingSource>(fn) : FundingSource::Cash;
    }
    gtk_widget_destroy(dlg);
    return ok && !ev.name.empty();
}

static void
on_horizon_changed(GtkComboBox* cmb, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageForecastPrivate*>(user_data);
    if (!priv || !priv->state) return;
    static const int kHorizons[5] = {12, 24, 36, 60, 120};
    int idx = gtk_combo_box_get_active(cmb);
    if (idx >= 0 && idx < 5)
        priv->state->horizon_months = kHorizons[idx];
    recompute_forecast(priv->state);
    populate_ui_from_state(priv);
}

static void
on_refresh_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageForecastPrivate*>(user_data);
    load_baseline_from_book(priv->state);
    recompute_forecast(priv->state);
    populate_ui_from_state(priv);
}

static void
on_edit_baseline_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageForecastPrivate*>(user_data);
    if (!priv || !priv->state) return;

    GtkWidget* top = priv->root_widget ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        _("Edit Forecast Baseline & Assumptions"),
        GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr,
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        _("_Cancel"), GTK_RESPONSE_CANCEL,
        _("_Apply"), GTK_RESPONSE_OK,
        nullptr);

    GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
    gtk_box_pack_start(GTK_BOX(content), grid, TRUE, TRUE, 0);

    auto& b = priv->state->baseline;
    auto mk_spin = [&](double lo, double hi, double step, double val) {
        GtkWidget* s = gtk_spin_button_new_with_range(lo, hi, step);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), val);
        return s;
    };
    GtkWidget* sp_cash = mk_spin(-1e7, 1e8, 500.0, b.starting_cash);
    GtkWidget* sp_inv = mk_spin(0.0, 1e8, 1000.0, b.starting_investments);
    GtkWidget* sp_debt = mk_spin(0.0, 1e8, 500.0, b.starting_debt);
    GtkWidget* sp_inc = mk_spin(0.0, 1e7, 100.0, b.monthly_income);
    GtkWidget* sp_exp = mk_spin(0.0, 1e7, 100.0, b.monthly_expenses);
    GtkWidget* sp_ret = mk_spin(-20.0, 30.0, 0.5, b.annual_invest_return_pct);
    GtkWidget* sp_yld = mk_spin(0.0, 15.0, 0.25, b.annual_cash_yield_pct);
    GtkWidget* sp_inf = mk_spin(0.0, 15.0, 0.25, b.annual_inflation_pct);
    GtkWidget* sp_swp = mk_spin(0.0, 1e7, 1000.0, b.cash_sweep_floor);

    auto attach = [&](int r, const char* lbl, GtkWidget* w) {
        GtkWidget* l = gtk_label_new(lbl);
        gtk_widget_set_halign(l, GTK_ALIGN_START);
        gtk_grid_attach(GTK_GRID(grid), l, 0, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), w, 1, r, 1, 1);
    };
    attach(0, _("Starting Liquid Cash ($):"), sp_cash);
    attach(1, _("Starting Investments ($):"), sp_inv);
    attach(2, _("Starting Debt ($):"), sp_debt);
    attach(3, _("Monthly Income ($):"), sp_inc);
    attach(4, _("Monthly Expenses ($):"), sp_exp);
    attach(5, _("Annual Investment Return (%):"), sp_ret);
    attach(6, _("Annual Cash Yield (%):"), sp_yld);
    attach(7, _("Annual Expense Inflation (%):"), sp_inf);
    attach(8, _("Cash Sweep Floor ($, 0=off):"), sp_swp);

    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK)
    {
        b.starting_cash = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_cash));
        b.starting_investments = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_inv));
        b.starting_debt = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_debt));
        b.monthly_income = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_inc));
        b.monthly_expenses = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_exp));
        b.annual_invest_return_pct = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_ret));
        b.annual_cash_yield_pct = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_yld));
        b.annual_inflation_pct = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_inf));
        b.cash_sweep_floor = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_swp));
        recompute_forecast(priv->state);
        populate_ui_from_state(priv);
    }
    gtk_widget_destroy(dlg);
}

static void
on_add_event_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageForecastPrivate*>(user_data);
    if (!priv || !priv->state) return;
    GtkWidget* top = priv->root_widget ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    LifeEvent ev;
    ev.id = "ev_" + std::to_string(priv->state->events.size() + 1);
    if (run_event_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr, ev, true))
    {
        priv->state->events.push_back(std::move(ev));
        save_events_to_disk(priv->state);
        recompute_forecast(priv->state);
        populate_ui_from_state(priv);
    }
}

static int
selected_event_index(GncPluginPageForecastPrivate* priv)
{
    if (!priv || !priv->events_view) return -1;
    GtkTreeSelection* sel = gtk_tree_view_get_selection(priv->events_view);
    GtkTreeModel* model = nullptr;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter))
        return -1;
    gint idx = -1;
    gtk_tree_model_get(model, &iter, 0, &idx, -1);
    if (idx < 0 || static_cast<size_t>(idx) >= priv->state->events.size())
        return -1;
    return idx;
}

static void
on_toggle_event_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageForecastPrivate*>(user_data);
    int idx = selected_event_index(priv);
    if (idx < 0) return;
    priv->state->events[static_cast<size_t>(idx)].enabled =
        !priv->state->events[static_cast<size_t>(idx)].enabled;
    save_events_to_disk(priv->state);
    recompute_forecast(priv->state);
    populate_ui_from_state(priv);
}

static void
on_edit_event_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageForecastPrivate*>(user_data);
    int idx = selected_event_index(priv);
    if (idx < 0) return;
    GtkWidget* top = priv->root_widget ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    if (run_event_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr,
                         priv->state->events[static_cast<size_t>(idx)], false))
    {
        save_events_to_disk(priv->state);
        recompute_forecast(priv->state);
        populate_ui_from_state(priv);
    }
}

static void
on_delete_event_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageForecastPrivate*>(user_data);
    int idx = selected_event_index(priv);
    if (idx < 0) return;
    priv->state->events.erase(priv->state->events.begin() + idx);
    save_events_to_disk(priv->state);
    recompute_forecast(priv->state);
    populate_ui_from_state(priv);
}

static void
show_forecast_help_dialog(GtkWindow* parent)
{
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        _("Net Worth & Cashflow Forecast Help"),
        parent,
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        _("_Close"), GTK_RESPONSE_CLOSE,
        nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 620, 400);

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

    add_tab(_("What-If Sandbox"),
        "NET WORTH & CASHFLOW FORECASTING\n\n"
        "• Auto-loads your current Liquid Cash, Investments, Debt, and 6-month average Income & Expenses.\n"
        "• Add What-If Life Events (car purchase, bonus, daycare, raise, roof capex) and toggle them ON/OFF\n"
        "  to compare your Scenario trajectory against your Baseline.\n"
        "• Watch the 'Min Scenario Cash' KPI card for [CRUNCH] warnings if an event drives liquid cash negative.\n"
        "• Events are saved in forecast-events.json in your GnuCash user config directory.\n"
        "• Press F1 anytime while on this tab to reopen this Help window.\n");

    gtk_widget_show_all(dlg);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

static void
on_help_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageForecastPrivate*>(user_data);
    GtkWidget* top = (priv && priv->root_widget) ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    show_forecast_help_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
}

static void
on_forecast_f1_help(GncPluginPage* page)
{
    auto* priv = static_cast<GncPluginPageForecastPrivate*>(
        g_type_instance_get_private(reinterpret_cast<GTypeInstance*>(page), GNC_TYPE_PLUGIN_PAGE_FORECAST));
    GtkWidget* top = (priv && priv->root_widget) ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    show_forecast_help_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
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

G_DEFINE_TYPE_WITH_PRIVATE(GncPluginPageForecast, gnc_plugin_page_forecast, GNC_TYPE_PLUGIN_PAGE)

#define GNC_PLUGIN_PAGE_FORECAST_GET_PRIVATE(o) \
    ((GncPluginPageForecastPrivate*)gnc_plugin_page_forecast_get_instance_private(GNC_PLUGIN_PAGE_FORECAST(o)))

static void gnc_plugin_page_forecast_finalize(GObject* object);
static GtkWidget* gnc_plugin_page_forecast_create_widget(GncPluginPage* plugin_page);
static void gnc_plugin_page_forecast_destroy_widget(GncPluginPage* plugin_page);
static void gnc_plugin_page_forecast_save_page(GncPluginPage*, GKeyFile*, const gchar*) {}
static GncPluginPage* gnc_plugin_page_forecast_recreate_page(GtkWidget*, GKeyFile*, const gchar*)
{
    return gnc_plugin_page_forecast_new();
}

static void
gnc_plugin_page_forecast_class_init(GncPluginPageForecastClass* klass)
{
    GObjectClass* object_class = G_OBJECT_CLASS(klass);
    GncPluginPageClass* gnc_plugin_class = GNC_PLUGIN_PAGE_CLASS(klass);

    object_class->finalize = gnc_plugin_page_forecast_finalize;

    gnc_plugin_class->tab_icon = GNC_ICON_BUDGET;
    gnc_plugin_class->plugin_name = GNC_PLUGIN_PAGE_FORECAST_NAME;
    gnc_plugin_class->create_widget = gnc_plugin_page_forecast_create_widget;
    gnc_plugin_class->destroy_widget = gnc_plugin_page_forecast_destroy_widget;
    gnc_plugin_class->save_page = gnc_plugin_page_forecast_save_page;
    gnc_plugin_class->recreate_page = gnc_plugin_page_forecast_recreate_page;
}

static void
gnc_plugin_page_forecast_init(GncPluginPageForecast* page)
{
    auto* priv = GNC_PLUGIN_PAGE_FORECAST_GET_PRIVATE(page);
    priv->owner_page = page;
    priv->state = new ForecastPageState();

    std::time_t now = std::time(nullptr);
    std::tm tm_now{};
    localtime_r(&now, &tm_now);
    priv->state->start_year = tm_now.tm_year + 1900;
    priv->state->start_month = tm_now.tm_mon + 1;

    load_events_from_disk(priv->state);
    gnc_plugin_page_add_book(GNC_PLUGIN_PAGE(page), gnc_get_current_book());
}

static void
gnc_plugin_page_forecast_finalize(GObject* object)
{
    g_return_if_fail(GNC_IS_PLUGIN_PAGE_FORECAST(object));
    auto* page = GNC_PLUGIN_PAGE_FORECAST(object);
    auto* priv = GNC_PLUGIN_PAGE_FORECAST_GET_PRIVATE(page);
    delete priv->state;
    priv->state = nullptr;
    G_OBJECT_CLASS(gnc_plugin_page_forecast_parent_class)->finalize(object);
}

static GtkWidget*
gnc_plugin_page_forecast_create_widget(GncPluginPage* plugin_page)
{
    auto* page = GNC_PLUGIN_PAGE_FORECAST(plugin_page);
    auto* priv = GNC_PLUGIN_PAGE_FORECAST_GET_PRIVATE(page);
    if (priv->root_widget)
        return priv->root_widget;

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(root), 8);
    priv->root_widget = root;

    // Header bar
    GtkWidget* tbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* title = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(title), _("<b>Net Worth &amp; Cashflow Forecast (What-If Sandbox)</b>"));
    gtk_box_pack_start(GTK_BOX(tbar), title, FALSE, FALSE, 4);

    gtk_box_pack_start(GTK_BOX(tbar), gtk_label_new(_("Horizon:")), FALSE, FALSE, 4);
    priv->combo_horizon = GTK_COMBO_BOX_TEXT(gtk_combo_box_text_new());
    gtk_combo_box_text_append_text(priv->combo_horizon, _("12 Months (1 Yr)"));
    gtk_combo_box_text_append_text(priv->combo_horizon, _("24 Months (2 Yr)"));
    gtk_combo_box_text_append_text(priv->combo_horizon, _("36 Months (3 Yr)"));
    gtk_combo_box_text_append_text(priv->combo_horizon, _("60 Months (5 Yr)"));
    gtk_combo_box_text_append_text(priv->combo_horizon, _("120 Months (10 Yr)"));
    gtk_combo_box_set_active(GTK_COMBO_BOX(priv->combo_horizon), 3);
    g_signal_connect(priv->combo_horizon, "changed", G_CALLBACK(on_horizon_changed), priv);
    gtk_box_pack_start(GTK_BOX(tbar), GTK_WIDGET(priv->combo_horizon), FALSE, FALSE, 0);

    GtkWidget* btn_help = gtk_button_new_with_label(_("Help (F1)"));
    g_signal_connect(btn_help, "clicked", G_CALLBACK(on_help_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_help, FALSE, FALSE, 0);

    GtkWidget* btn_refresh = gtk_button_new_with_label(_("Refresh from Book"));
    gtk_style_context_add_class(gtk_widget_get_style_context(btn_refresh), "suggested-action");
    g_signal_connect(btn_refresh, "clicked", G_CALLBACK(on_refresh_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_refresh, FALSE, FALSE, 0);

    GtkWidget* btn_add = gtk_button_new_with_label(_("Add What-If Event"));
    g_signal_connect(btn_add, "clicked", G_CALLBACK(on_add_event_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_add, FALSE, FALSE, 0);

    GtkWidget* btn_base = gtk_button_new_with_label(_("Edit Baseline"));
    g_signal_connect(btn_base, "clicked", G_CALLBACK(on_edit_baseline_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_base, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(root), tbar, FALSE, FALSE, 0);

    // 5 KPI Cards
    GtkWidget* kpi_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous(GTK_BOX(kpi_row), TRUE);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Baseline End Net Worth"), &priv->lbl_kpi_base_nw), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Scenario End Net Worth"), &priv->lbl_kpi_scen_nw), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Min Scenario Cash"), &priv->lbl_kpi_min_cash), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("End Investments"), &priv->lbl_kpi_invest), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Baseline Surplus"), &priv->lbl_kpi_surplus), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), kpi_row, FALSE, FALSE, 2);

    // Notebook
    GtkWidget* nb = gtk_notebook_new();
    gtk_box_pack_start(GTK_BOX(root), nb, TRUE, TRUE, 0);

    // Tab 1: Trajectory Chart
    GtkWidget* tab_chart = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_chart), 6);
    GtkWidget* csum = gtk_label_new("");
    gtk_widget_set_halign(csum, GTK_ALIGN_START);
    priv->lbl_chart_summary = GTK_LABEL(csum);
    gtk_box_pack_start(GTK_BOX(tab_chart), csum, FALSE, FALSE, 2);

    GtkWidget* da = gtk_drawing_area_new();
    priv->chart_area = GTK_DRAWING_AREA(da);
    g_signal_connect(da, "draw", G_CALLBACK(on_draw_trajectory), priv);
    gtk_box_pack_start(GTK_BOX(tab_chart), da, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_chart, gtk_label_new(_("Net Worth & Cash Trajectory")));

    // Tab 2: What-If Life Events
    GtkWidget* tab_ev = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_ev), 6);
    GtkWidget* ev_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* btn_tog = gtk_button_new_with_label(_("Toggle ON/OFF"));
    g_signal_connect(btn_tog, "clicked", G_CALLBACK(on_toggle_event_clicked), priv);
    GtkWidget* btn_ed = gtk_button_new_with_label(_("Edit Selected"));
    g_signal_connect(btn_ed, "clicked", G_CALLBACK(on_edit_event_clicked), priv);
    GtkWidget* btn_del = gtk_button_new_with_label(_("Delete Selected"));
    g_signal_connect(btn_del, "clicked", G_CALLBACK(on_delete_event_clicked), priv);
    gtk_box_pack_start(GTK_BOX(ev_bar), btn_tog, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ev_bar), btn_ed, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ev_bar), btn_del, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab_ev), ev_bar, FALSE, FALSE, 0);

    priv->events_store = gtk_list_store_new(8,
        G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* ev_sw = make_tree_view_scrolled(
        GTK_TREE_MODEL(priv->events_store),
        {{"Active", 1}, {"Event Name", 2}, {"Type", 3}, {"Amount", 4},
         {"Start", 5}, {"Duration", 6}, {"Funding", 7}},
        {false, false, false, true, false, false, false},
        &priv->events_view);
    gtk_box_pack_start(GTK_BOX(tab_ev), ev_sw, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_ev, gtk_label_new(_("What-If Life Events")));

    // Tab 3: Monthly Projection Table
    priv->proj_store = gtk_list_store_new(8,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* proj_sw = make_tree_view_scrolled(
        GTK_TREE_MODEL(priv->proj_store),
        {{"Month", 0}, {"Baseline NW", 1}, {"Scenario NW", 2}, {"Delta NW", 3},
         {"Scenario Cash", 4}, {"Investments", 5}, {"Debt", 6}, {"Monthly Cashflow", 7}},
        {false, true, true, true, true, true, true, true});
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), proj_sw, gtk_label_new(_("Monthly Projection")));

    g_object_set_data(G_OBJECT(plugin_page), "gnc-page-help-fn",
                      reinterpret_cast<gpointer>(on_forecast_f1_help));

    gtk_widget_show_all(root);
    load_baseline_from_book(priv->state);
    recompute_forecast(priv->state);
    populate_ui_from_state(priv);
    return root;
}

static void
gnc_plugin_page_forecast_destroy_widget(GncPluginPage* plugin_page)
{
    auto* page = GNC_PLUGIN_PAGE_FORECAST(plugin_page);
    auto* priv = GNC_PLUGIN_PAGE_FORECAST_GET_PRIVATE(page);
    if (priv->root_widget)
    {
        if (priv->events_store) g_object_unref(priv->events_store);
        if (priv->proj_store) g_object_unref(priv->proj_store);
        priv->events_store = nullptr;
        priv->proj_store = nullptr;
        priv->events_view = nullptr;
        priv->chart_area = nullptr;
        priv->root_widget = nullptr;
    }
}

extern "C" GncPluginPage*
gnc_plugin_page_forecast_new(void)
{
    auto* page = GNC_PLUGIN_PAGE_FORECAST(g_object_new(GNC_TYPE_PLUGIN_PAGE_FORECAST, nullptr));
    g_object_set(G_OBJECT(page), "page-name", _("Net Worth Forecast"), nullptr);
    return GNC_PLUGIN_PAGE(page);
}
