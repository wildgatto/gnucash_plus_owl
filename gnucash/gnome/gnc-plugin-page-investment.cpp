/********************************************************************
 * gnc-plugin-page-investment.cpp -- Investment Allocation, Fee     *
 * Drag, and Tax-Lot / Harvesting Dashboard page for GnuCash.       *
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
#include <map>
#include <string>
#include <vector>

#include "Account.h"
#include "Split.h"
#include "Transaction.h"
#include "gnc-commodity.h"
#include "gnc-filepath-utils.h"
#include "gnc-icons.h"
#include "gnc-investment-engine.hpp"
#include "gnc-lot.h"
#include "gnc-main-window.h"
#include "gnc-plugin-page-investment.h"
#include "gnc-pricedb.h"
#include "gnc-session.h"
#include "gnc-ui-util.h"

using namespace gnc::investment;

namespace {

std::string to_lower_copy(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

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

std::string fmt_epoch_iso(int64_t epoch)
{
    if (epoch <= 0)
        return "—";
    std::time_t t = static_cast<std::time_t>(epoch);
    std::tm tm_utc{};
    gmtime_r(&t, &tm_utc);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d",
                  tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday);
    return buf;
}

struct InvestmentPageState
{
    TargetAllocation targets;
    std::map<std::string, double> custom_er_bps;
    double harvest_threshold = 100.0;
    InvestmentDashboardSummary summary;
};

struct GncPluginPageInvestmentPrivate
{
    GncPluginPageInvestment* owner_page = nullptr;
    GtkWidget* root_widget = nullptr;

    // KPI Labels
    GtkLabel* lbl_kpi_value = nullptr;
    GtkLabel* lbl_kpi_gain = nullptr;
    GtkLabel* lbl_kpi_fees = nullptr;
    GtkLabel* lbl_kpi_buckets = nullptr;
    GtkLabel* lbl_kpi_harvest = nullptr;

    // Tab 1: Allocation & Drift
    GtkDrawingArea* alloc_area = nullptr;
    GtkListStore* alloc_store = nullptr;

    // Tab 2: Holdings
    GtkListStore* holdings_store = nullptr;

    // Tab 3: Tax Lots & Harvesting
    GtkComboBoxText* combo_lot_filter = nullptr;
    GtkLabel* lbl_lot_summary = nullptr;
    GtkListStore* lot_store = nullptr;

    // Tab 4: Fee Drag
    GtkLabel* lbl_fee_summary = nullptr;
    GtkListStore* fee_store = nullptr;

    InvestmentPageState* state = nullptr;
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
load_settings(InvestmentPageState* st)
{
    if (!st) return;
    gchar* path = gnc_build_userdata_path("investment-settings.conf");
    if (!path) return;

    GKeyFile* kf = g_key_file_new();
    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, nullptr))
    {
        for (size_t i = 0; i < static_cast<size_t>(AssetClass::Count); ++i)
        {
            std::string key = "target_" + std::to_string(i);
            if (g_key_file_has_key(kf, "Targets", key.c_str(), nullptr))
                st->targets.pcts[i] = g_key_file_get_double(kf, "Targets", key.c_str(), nullptr);
        }
        if (g_key_file_has_key(kf, "Settings", "harvest_threshold", nullptr))
            st->harvest_threshold = g_key_file_get_double(kf, "Settings", "harvest_threshold", nullptr);

        if (g_key_file_has_group(kf, "CustomER"))
        {
            gsize n_keys = 0;
            gchar** keys = g_key_file_get_keys(kf, "CustomER", &n_keys, nullptr);
            if (keys)
            {
                for (gsize i = 0; i < n_keys; ++i)
                    st->custom_er_bps[keys[i]] = g_key_file_get_double(kf, "CustomER", keys[i], nullptr);
                g_strfreev(keys);
            }
        }
    }
    g_key_file_free(kf);
    g_free(path);
}

static void
save_settings(const InvestmentPageState* st)
{
    if (!st) return;
    gchar* path = gnc_build_userdata_path("investment-settings.conf");
    if (!path) return;

    GKeyFile* kf = g_key_file_new();
    for (size_t i = 0; i < static_cast<size_t>(AssetClass::Count); ++i)
    {
        std::string key = "target_" + std::to_string(i);
        g_key_file_set_double(kf, "Targets", key.c_str(), st->targets.pcts[i]);
    }
    g_key_file_set_double(kf, "Settings", "harvest_threshold", st->harvest_threshold);
    for (const auto& kv : st->custom_er_bps)
        g_key_file_set_double(kf, "CustomER", kv.first.c_str(), kv.second);

    g_key_file_save_to_file(kf, path, nullptr);
    g_key_file_free(kf);
    g_free(path);
}

static bool
is_investment_cash_account(const std::string& full_name_low)
{
    const bool in_inv_tree =
        full_name_low.find("invest") != std::string::npos ||
        full_name_low.find("brokerage") != std::string::npos ||
        full_name_low.find("retire") != std::string::npos ||
        full_name_low.find("401k") != std::string::npos ||
        full_name_low.find("ira") != std::string::npos ||
        full_name_low.find("roth") != std::string::npos ||
        full_name_low.find("hsa") != std::string::npos;
    if (!in_inv_tree)
        return false;
    return full_name_low.find("cash") != std::string::npos ||
           full_name_low.find("sweep") != std::string::npos ||
           full_name_low.find("money market") != std::string::npos ||
           full_name_low.find("settlement") != std::string::npos;
}

static bool
is_investment_fee_account(const std::string& full_name_low)
{
    return full_name_low.find("advisory fee") != std::string::npos ||
           full_name_low.find("management fee") != std::string::npos ||
           full_name_low.find("brokerage fee") != std::string::npos ||
           full_name_low.find("commission") != std::string::npos ||
           (full_name_low.find("invest") != std::string::npos &&
            full_name_low.find("fee") != std::string::npos);
}

static double
lookup_latest_price(GNCPriceDB* pdb, const gnc_commodity* comm, const gnc_commodity* def_curr)
{
    if (!pdb || !comm)
        return 0.0;
    if (comm == def_curr)
        return 1.0;

    GNCPrice* pr = gnc_pricedb_lookup_latest(pdb, comm, def_curr);
    if (pr)
    {
        double val = gnc_numeric_to_double(gnc_price_get_value(pr));
        gnc_price_unref(pr);
        if (val > 0.0)
            return val;
    }

    PriceList* plist = gnc_pricedb_lookup_latest_any_currency(pdb, comm);
    double val = 0.0;
    if (plist)
    {
        GNCPrice* first = static_cast<GNCPrice*>(plist->data);
        if (first)
            val = gnc_numeric_to_double(gnc_price_get_value(first));
        gnc_price_list_destroy(plist);
    }
    return val;
}

static void
load_book_data(GncPluginPageInvestmentPrivate* priv)
{
    if (!priv || !priv->state)
        return;

    QofBook* book = gnc_get_current_book();
    if (!book)
        return;
    Account* root = gnc_book_get_root_account(book);
    if (!root)
        return;

    const gnc_commodity* def_curr = gnc_default_currency();
    GNCPriceDB* pdb = gnc_pricedb_get_db(book);
    const int64_t now_ep = static_cast<int64_t>(std::time(nullptr));
    const int64_t year_ago_ep = now_ep - static_cast<int64_t>(365) * 86400;

    std::vector<HoldingInput> holdings;
    std::vector<TaxLotInput> lots;
    std::vector<LedgerFeeTxn> fees_12m;

    GList* all_accts = gnc_account_get_descendants_sorted(root);
    for (GList* n = all_accts; n; n = n->next)
    {
        Account* a = GNC_ACCOUNT(n->data);
        if (!a) continue;

        const GNCAccountType t = xaccAccountGetType(a);
        const bool is_leaf = (gnc_account_n_children(a) == 0);
        if (!is_leaf && xaccAccountGetPlaceholder(a))
            continue;

        gchar* fn_raw = gnc_account_get_full_name(a);
        std::string full_name = fn_raw ? fn_raw : "";
        g_free(fn_raw);
        std::string low_name = to_lower_copy(full_name);

        if (t == ACCT_TYPE_EXPENSE && is_investment_fee_account(low_name))
        {
            for (GList* sl = xaccAccountGetSplitList(a); sl; sl = sl->next)
            {
                Split* sp = GNC_SPLIT(sl->data);
                Transaction* tr = xaccSplitGetParent(sp);
                if (!tr) continue;
                int64_t ep = static_cast<int64_t>(xaccTransGetDate(tr));
                if (ep < year_ago_ep || ep > now_ep)
                    continue;
                double amt = gnc_numeric_to_double(xaccSplitGetValue(sp));
                if (amt > 0.01)
                {
                    const char* desc = xaccTransGetDescription(tr);
                    fees_12m.push_back({ep, full_name, desc ? desc : "", amt});
                }
            }
            continue;
        }

        const bool is_sec_acct = (t == ACCT_TYPE_STOCK || t == ACCT_TYPE_MUTUAL);
        const bool is_inv_cash = ((t == ACCT_TYPE_BANK || t == ACCT_TYPE_CASH || t == ACCT_TYPE_ASSET) &&
                                  is_investment_cash_account(low_name));
        if (!is_sec_acct && !is_inv_cash)
            continue;

        const gnc_commodity* comm = xaccAccountGetCommodity(a);
        std::string symbol = (comm && gnc_commodity_get_mnemonic(comm))
                                 ? gnc_commodity_get_mnemonic(comm)
                                 : "";
        std::string comm_name = (comm && gnc_commodity_get_fullname(comm))
                                    ? gnc_commodity_get_fullname(comm)
                                    : "";

        double shares = gnc_numeric_to_double(xaccAccountGetBalance(a));
        double mkt_val = gnc_numeric_to_double(
            xaccAccountGetBalanceInCurrency(a, def_curr, FALSE));
        double latest_price = lookup_latest_price(pdb, comm, def_curr);

        if (latest_price <= 0.0 && std::abs(shares) > 1e-6 && std::abs(mkt_val) > 0.01)
            latest_price = mkt_val / shares;
        else if (std::abs(mkt_val) < 0.01 && std::abs(shares) > 1e-6 && latest_price > 0.0)
            mkt_val = shares * latest_price;

        if (std::abs(mkt_val) < 0.01 && std::abs(shares) < 1e-6)
            continue;

        TaxBucket tb = classify_tax_bucket(full_name);

        // Extract explicit GNCLots if present, else synthesize FIFO lots from splits
        double total_cost_basis = 0.0;
        std::vector<TaxLotInput> acct_lots;

        if (is_sec_acct)
        {
            LotList* lot_list = xaccAccountGetLotList(a);
            for (LotList* ln = lot_list; ln; ln = ln->next)
            {
                GNCLot* lot = GNC_LOT(ln->data);
                if (!lot || gnc_lot_is_closed(lot))
                    continue;

                double lot_sh = gnc_numeric_to_double(gnc_lot_get_balance(lot));
                if (std::abs(lot_sh) < 1e-6)
                    continue;

                double lot_cost = 0.0;
                int64_t earliest_ep = 0;
                for (SplitList* sl = gnc_lot_get_split_list(lot); sl; sl = sl->next)
                {
                    Split* sp = GNC_SPLIT(sl->data);
                    Transaction* tr = xaccSplitGetParent(sp);
                    if (tr)
                    {
                        int64_t ep = static_cast<int64_t>(xaccTransGetDate(tr));
                        if (earliest_ep == 0 || (ep > 0 && ep < earliest_ep))
                            earliest_ep = ep;
                    }
                    lot_cost += gnc_numeric_to_double(xaccSplitGetValue(sp));
                }

                const char* title = gnc_lot_get_title(lot);
                TaxLotInput tli;
                tli.account_name = full_name;
                tli.symbol = symbol;
                tli.lot_title = (title && *title) ? title : "Lot";
                tli.tax_bucket = tb;
                tli.open_epoch = earliest_ep;
                tli.shares = lot_sh;
                tli.cost_basis = lot_cost;
                tli.market_value = (latest_price > 0.0) ? (lot_sh * latest_price) : lot_cost;
                tli.is_closed = false;

                total_cost_basis += lot_cost;
                acct_lots.push_back(std::move(tli));
            }

            if (acct_lots.empty())
            {
                std::vector<SplitLotInput> sp_inputs;
                for (GList* sl = xaccAccountGetSplitList(a); sl; sl = sl->next)
                {
                    Split* sp = GNC_SPLIT(sl->data);
                    Transaction* tr = xaccSplitGetParent(sp);
                    if (!tr) continue;
                    SplitLotInput sli;
                    sli.post_epoch = static_cast<int64_t>(xaccTransGetDate(tr));
                    sli.shares_delta = gnc_numeric_to_double(xaccSplitGetAmount(sp));
                    sli.value_delta = gnc_numeric_to_double(xaccSplitGetValue(sp));
                    sp_inputs.push_back(std::move(sli));
                }
                acct_lots = compute_fifo_lots_from_splits(
                    full_name, symbol, tb, sp_inputs, latest_price);
                for (const auto& l : acct_lots)
                    total_cost_basis += l.cost_basis;
            }
        }
        else
        {
            total_cost_basis = mkt_val;
        }

        for (auto& l : acct_lots)
            lots.push_back(std::move(l));

        HoldingInput hi;
        hi.account_name = full_name;
        hi.symbol = symbol;
        hi.commodity_name = comm_name;
        hi.shares = shares;
        hi.latest_price = latest_price;
        hi.market_value = mkt_val;
        hi.cost_basis = total_cost_basis;
        auto er_it = priv->state->custom_er_bps.find(symbol);
        if (er_it != priv->state->custom_er_bps.end())
            hi.annual_fee_bps = er_it->second;
        holdings.push_back(std::move(hi));
    }
    g_list_free(all_accts);

    priv->state->summary = analyze_portfolio(
        holdings, lots, fees_12m, priv->state->targets, now_ep, priv->state->harvest_threshold);
}

static gboolean
on_draw_allocation(GtkWidget* widget, cairo_t* cr, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageInvestmentPrivate*>(user_data);
    const int w = gtk_widget_get_allocated_width(widget);
    const int h = gtk_widget_get_allocated_height(widget);

    cairo_set_source_rgb(cr, 0.99, 0.99, 1.0);
    cairo_paint(cr);

    if (!priv || !priv->state || priv->state->summary.asset_allocation.empty() ||
        priv->state->summary.total_market_value <= 0.01)
    {
        cairo_set_source_rgb(cr, 0.45, 0.48, 0.52);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 13.0);
        cairo_move_to(cr, 20.0, h * 0.5);
        cairo_show_text(cr, "No investment holdings found in this book.");
        return FALSE;
    }

    const auto& slices = priv->state->summary.asset_allocation;
    static const double palette[7][3] = {
        {0.16, 0.44, 0.78}, // US Equity (blue)
        {0.13, 0.62, 0.52}, // Intl Equity (teal)
        {0.55, 0.43, 0.75}, // Fixed Income (purple)
        {0.85, 0.53, 0.16}, // Real Estate (amber)
        {0.42, 0.56, 0.32}, // Cash (olive)
        {0.78, 0.30, 0.35}, // Alternatives (crimson)
        {0.55, 0.58, 0.62}  // Other (slate)
    };

    const double cx = std::min(w * 0.30, 165.0);
    const double cy = h * 0.48;
    const double r_outer = std::max(45.0, std::min(cx - 24.0, h * 0.38));
    const double r_inner = r_outer * 0.55;

    double angle = -M_PI * 0.5;
    for (size_t i = 0; i < slices.size(); ++i)
    {
        if (slices[i].actual_pct <= 0.05)
            continue;
        double sweep = (slices[i].actual_pct / 100.0) * 2.0 * M_PI;
        cairo_set_source_rgb(cr, palette[i % 7][0], palette[i % 7][1], palette[i % 7][2]);
        cairo_move_to(cr, cx + r_outer * std::cos(angle), cy + r_outer * std::sin(angle));
        cairo_arc(cr, cx, cy, r_outer, angle, angle + sweep);
        cairo_arc_negative(cr, cx, cy, r_inner, angle + sweep, angle);
        cairo_close_path(cr);
        cairo_fill(cr);
        angle += sweep;
    }

    // Center label
    cairo_set_source_rgb(cr, 0.15, 0.18, 0.22);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12.0);
    std::string tot_str = fmt_grouped_money(priv->state->summary.total_market_value);
    cairo_text_extents_t ext{};
    cairo_text_extents(cr, tot_str.c_str(), &ext);
    cairo_move_to(cr, cx - ext.width * 0.5, cy + 4.0);
    cairo_show_text(cr, tot_str.c_str());

    // Legend + Target vs Actual bars on right
    double lx = std::max(cx + r_outer + 28.0, w * 0.52);
    double ly = 34.0;
    cairo_set_font_size(cr, 11.5);
    cairo_move_to(cr, lx, 18.0);
    cairo_show_text(cr, "Asset Class (Actual vs Target)");

    for (size_t i = 0; i < slices.size(); ++i)
    {
        if (slices[i].market_value <= 0.01 && slices[i].target_pct <= 0.01)
            continue;
        cairo_set_source_rgb(cr, palette[i % 7][0], palette[i % 7][1], palette[i % 7][2]);
        cairo_rectangle(cr, lx, ly - 9.0, 10.0, 10.0);
        cairo_fill(cr);

        cairo_set_source_rgb(cr, 0.18, 0.20, 0.24);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%s: %.1f%% (Tgt %.0f%%)",
                      slices[i].label.c_str(), slices[i].actual_pct, slices[i].target_pct);
        cairo_move_to(cr, lx + 16.0, ly);
        cairo_show_text(cr, buf);
        ly += 24.0;
    }

    return FALSE;
}

static void
populate_lots_store(GncPluginPageInvestmentPrivate* priv)
{
    if (!priv || !priv->state || !priv->lot_store)
        return;
    gtk_list_store_clear(priv->lot_store);

    const int filter_idx = priv->combo_lot_filter
                               ? gtk_combo_box_get_active(GTK_COMBO_BOX(priv->combo_lot_filter))
                               : 0;

    for (const auto& row : priv->state->summary.tax_lots)
    {
        if (filter_idx == 1 && row.tax_bucket != TaxBucket::Taxable)
            continue;
        if (filter_idx == 2 && !row.harvest_candidate)
            continue;
        if (filter_idx == 3 && row.is_long_term)
            continue;

        GtkTreeIter iter;
        gtk_list_store_append(priv->lot_store, &iter);
        std::string term = row.is_long_term
                               ? "Long-Term"
                               : ("Short-Term (" + std::to_string(row.days_until_lt) + "d)");
        std::string flag = row.harvest_candidate
                               ? "HARVEST LOSS"
                               : (row.tax_bucket == TaxBucket::Taxable ? "Taxable" : "Sheltered");
        char gain_buf[64];
        std::snprintf(gain_buf, sizeof(gain_buf), "%s (%.1f%%)",
                      fmt_signed_money(row.unrealized_gain).c_str(), row.unrealized_gain_pct);

        gtk_list_store_set(priv->lot_store, &iter,
                           0, row.account_name.c_str(),
                           1, row.symbol.c_str(),
                           2, row.lot_title.c_str(),
                           3, fmt_epoch_iso(row.open_epoch).c_str(),
                           4, row.holding_days,
                           5, term.c_str(),
                           6, row.shares,
                           7, fmt_grouped_money(row.cost_basis).c_str(),
                           8, fmt_grouped_money(row.market_value).c_str(),
                           9, gain_buf,
                           10, flag.c_str(),
                           -1);
    }
}

static void
populate_ui_from_state(GncPluginPageInvestmentPrivate* priv)
{
    if (!priv || !priv->state)
        return;
    const auto& s = priv->state->summary;

    // KPI Cards
    if (priv->lbl_kpi_value)
    {
        std::string txt = fmt_grouped_money(s.total_market_value) +
                          " (Basis " + fmt_grouped_money(s.total_cost_basis) + ")";
        gtk_label_set_text(priv->lbl_kpi_value, txt.c_str());
    }
    if (priv->lbl_kpi_gain)
    {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s (%+.1f%%)",
                      fmt_signed_money(s.total_unrealized_gain).c_str(),
                      s.total_unrealized_pct);
        gtk_label_set_text(priv->lbl_kpi_gain, buf);
    }
    if (priv->lbl_kpi_fees)
    {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%.1f bps | %s/yr",
                      s.weighted_er_bps,
                      fmt_grouped_money(s.total_annual_fee_drag).c_str());
        gtk_label_set_text(priv->lbl_kpi_fees, buf);
    }
    if (priv->lbl_kpi_buckets)
    {
        double tot = std::max(1.0, s.total_market_value);
        char buf[96];
        std::snprintf(buf, sizeof(buf), "Tax %.0f%% / Def %.0f%% / Roth %.0f%%",
                      100.0 * s.taxable_value / tot,
                      100.0 * s.tax_deferred_value / tot,
                      100.0 * s.tax_free_value / tot);
        gtk_label_set_text(priv->lbl_kpi_buckets, buf);
    }
    if (priv->lbl_kpi_harvest)
    {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s (%d lots)",
                      fmt_grouped_money(s.harvestable_loss_total).c_str(),
                      s.harvest_candidate_count);
        gtk_label_set_text(priv->lbl_kpi_harvest, buf);
    }

    // Tab 1: Allocation table
    if (priv->alloc_store)
    {
        gtk_list_store_clear(priv->alloc_store);
        for (const auto& sl : s.asset_allocation)
        {
            if (sl.market_value <= 0.01 && sl.target_pct <= 0.01)
                continue;
            GtkTreeIter iter;
            gtk_list_store_append(priv->alloc_store, &iter);
            char act_buf[32], tgt_buf[32], dr_buf[32];
            std::snprintf(act_buf, sizeof(act_buf), "%.1f%%", sl.actual_pct);
            std::snprintf(tgt_buf, sizeof(tgt_buf), "%.1f%%", sl.target_pct);
            std::snprintf(dr_buf, sizeof(dr_buf), "%+.1f%%", sl.drift_pct);
            std::string reb = (std::abs(sl.rebalance_dollars) < 25.0)
                                  ? "On Target"
                                  : ((sl.rebalance_dollars > 0 ? "Buy " : "Trim ") +
                                     fmt_grouped_money(std::abs(sl.rebalance_dollars)));
            gtk_list_store_set(priv->alloc_store, &iter,
                               0, sl.label.c_str(),
                               1, fmt_grouped_money(sl.market_value).c_str(),
                               2, act_buf,
                               3, tgt_buf,
                               4, dr_buf,
                               5, reb.c_str(),
                               -1);
        }
    }
    if (priv->alloc_area)
        gtk_widget_queue_draw(GTK_WIDGET(priv->alloc_area));

    // Tab 2: Holdings
    if (priv->holdings_store)
    {
        gtk_list_store_clear(priv->holdings_store);
        for (const auto& h : s.holdings)
        {
            GtkTreeIter iter;
            gtk_list_store_append(priv->holdings_store, &iter);
            char pr_buf[32], wt_buf[32], er_buf[32], gl_buf[64];
            std::snprintf(pr_buf, sizeof(pr_buf), "$%.2f", h.latest_price);
            std::snprintf(wt_buf, sizeof(wt_buf), "%.1f%%", h.weight_pct);
            std::snprintf(er_buf, sizeof(er_buf), "%.1f", h.annual_fee_bps);
            std::snprintf(gl_buf, sizeof(gl_buf), "%s (%.1f%%)",
                          fmt_signed_money(h.unrealized_gain).c_str(), h.unrealized_gain_pct);
            gtk_list_store_set(priv->holdings_store, &iter,
                               0, h.account_name.c_str(),
                               1, h.symbol.c_str(),
                               2, asset_class_label(h.asset_class),
                               3, tax_bucket_label(h.tax_bucket),
                               4, h.shares,
                               5, pr_buf,
                               6, fmt_grouped_money(h.market_value).c_str(),
                               7, fmt_grouped_money(h.cost_basis).c_str(),
                               8, gl_buf,
                               9, wt_buf,
                               10, er_buf,
                               -1);
        }
    }

    // Tab 3: Tax Lots
    if (priv->lbl_lot_summary)
    {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "Open Lots: %zu  |  Long-Term G/L: %s  |  Short-Term G/L: %s  |  Taxable Harvestable Losses: %s",
                      s.tax_lots.size(),
                      fmt_signed_money(s.lt_unrealized_gain).c_str(),
                      fmt_signed_money(s.st_unrealized_gain).c_str(),
                      fmt_grouped_money(s.harvestable_loss_total).c_str());
        gtk_label_set_text(priv->lbl_lot_summary, buf);
    }
    populate_lots_store(priv);

    // Tab 4: Fee Drag
    if (priv->lbl_fee_summary)
    {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "Estimated Annual Fund ER: %s (%.1f bps weighted)  +  12m Ledger Fees: %s  =  Total Annual Drag: %s",
                      fmt_grouped_money(s.total_estimated_er_dollars).c_str(),
                      s.weighted_er_bps,
                      fmt_grouped_money(s.explicit_fees_12m).c_str(),
                      fmt_grouped_money(s.total_annual_fee_drag).c_str());
        gtk_label_set_text(priv->lbl_fee_summary, buf);
    }
    if (priv->fee_store)
    {
        gtk_list_store_clear(priv->fee_store);
        for (const auto& f : s.fee_rows)
        {
            GtkTreeIter iter;
            gtk_list_store_append(priv->fee_store, &iter);
            char er_buf[32];
            std::snprintf(er_buf, sizeof(er_buf), "%.1f", f.er_bps);
            gtk_list_store_set(priv->fee_store, &iter,
                               0, f.source.c_str(),
                               1, f.account_name.c_str(),
                               2, fmt_grouped_money(f.market_value).c_str(),
                               3, er_buf,
                               4, fmt_grouped_money(f.estimated_er_dollars).c_str(),
                               5, fmt_grouped_money(f.explicit_fees_12m).c_str(),
                               6, fmt_grouped_money(f.total_annual_drag).c_str(),
                               -1);
        }
    }
}

static void
on_refresh_investment(GtkWidget*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageInvestmentPrivate*>(user_data);
    load_book_data(priv);
    populate_ui_from_state(priv);
}

static void
on_lot_filter_changed(GtkComboBox*, gpointer user_data)
{
    populate_lots_store(static_cast<GncPluginPageInvestmentPrivate*>(user_data));
}

static void
on_edit_targets_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageInvestmentPrivate*>(user_data);
    if (!priv || !priv->state) return;

    GtkWidget* top = priv->root_widget ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        _("Target Asset Allocation & Harvest Threshold"),
        GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr,
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        _("_Cancel"), GTK_RESPONSE_CANCEL,
        _("_Save & Recalculate"), GTK_RESPONSE_OK,
        nullptr);

    GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
    gtk_box_pack_start(GTK_BOX(content), grid, TRUE, TRUE, 0);

    std::vector<GtkWidget*> spins(static_cast<size_t>(AssetClass::Count), nullptr);
    int row = 0;
    for (size_t i = 0; i < static_cast<size_t>(AssetClass::Count); ++i)
    {
        GtkWidget* lbl = gtk_label_new(asset_class_label(static_cast<AssetClass>(i)));
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        GtkWidget* sp = gtk_spin_button_new_with_range(0.0, 100.0, 1.0);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp), priv->state->targets.pcts[i]);
        gtk_grid_attach(GTK_GRID(grid), lbl, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), sp, 1, row, 1, 1);
        spins[i] = sp;
        ++row;
    }

    GtkWidget* lbl_th = gtk_label_new(_("Tax-Loss Harvest Threshold ($):"));
    gtk_widget_set_halign(lbl_th, GTK_ALIGN_START);
    GtkWidget* sp_th = gtk_spin_button_new_with_range(0.0, 50000.0, 50.0);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp_th), priv->state->harvest_threshold);
    gtk_grid_attach(GTK_GRID(grid), lbl_th, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), sp_th, 1, row, 1, 1);

    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK)
    {
        for (size_t i = 0; i < static_cast<size_t>(AssetClass::Count); ++i)
            priv->state->targets.pcts[i] = gtk_spin_button_get_value(GTK_SPIN_BUTTON(spins[i]));
        priv->state->harvest_threshold = gtk_spin_button_get_value(GTK_SPIN_BUTTON(sp_th));
        save_settings(priv->state);
        load_book_data(priv);
        populate_ui_from_state(priv);
    }
    gtk_widget_destroy(dlg);
}

static void
show_investment_help_dialog(GtkWindow* parent)
{
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        _("Investment Allocation, Fees & Tax-Lots Help"),
        parent,
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        _("_Close"), GTK_RESPONSE_CLOSE,
        nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 660, 440);

    GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget* nb = gtk_notebook_new();
    gtk_container_set_border_width(GTK_CONTAINER(nb), 8);
    gtk_box_pack_start(GTK_BOX(content), nb, TRUE, TRUE, 0);

    auto add_help_tab = [&](const char* title, const char* body) {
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

    add_help_tab(_("Overview"),
        "INVESTMENT ALLOCATION, FEES & TAX-LOTS\n\n"
        "• Reads Stock, Mutual Fund, and Investment Cash/Sweep accounts from your open GnuCash book.\n"
        "• Groups holdings into 7 Asset Classes (US Equity, Intl Equity, Fixed Income, Real Estate, Cash, Alternatives, Other)\n"
        "  and 3 Tax Buckets (Taxable, Tax-Deferred 401k/IRA, Tax-Free Roth/HSA).\n"
        "• Click 'Edit Targets' to customize your target allocation % and tax-loss harvesting threshold.\n"
        "• Press F1 anytime while on this tab to reopen this Help window.\n");

    add_help_tab(_("Tax-Lots & Harvesting"),
        "TAX-LOT TRACKING & HARVESTING\n\n"
        "• If an account uses GnuCash Lots (Actions -> View Lots), open lots are read directly.\n"
        "• If no explicit GNCLots exist, FIFO lots are synthesized automatically from your buy/sell splits.\n"
        "• Short-Term (< 365 days) vs Long-Term (>= 365 days) holding periods are tracked per lot.\n"
        "• Taxable lots with unrealized losses exceeding your threshold are flagged as HARVEST LOSS candidates.\n"
        "  (Reminder: watch the 30-day IRS wash-sale rule across all accounts including IRAs.)\n");

    add_help_tab(_("Fee Drag"),
        "FEE DRAG ANALYZER\n\n"
        "• Combines estimated annual fund expense ratios (in basis points, 1 bps = 0.01%) with\n"
        "  explicit brokerage/advisory/commission fees recorded in Expense accounts over the past 12 months.\n"
        "• Common ETFs & index funds (VTI, VXUS, BND, FXAIX, etc.) have built-in ER estimates.\n");

    gtk_widget_show_all(dlg);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

static void
on_investment_help_clicked(GtkButton*, gpointer user_data)
{
    auto* priv = static_cast<GncPluginPageInvestmentPrivate*>(user_data);
    GtkWidget* top = (priv && priv->root_widget) ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    show_investment_help_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
}

static void
on_investment_f1_help(GncPluginPage* page)
{
    auto* priv = static_cast<GncPluginPageInvestmentPrivate*>(
        g_type_instance_get_private(reinterpret_cast<GTypeInstance*>(page), GNC_TYPE_PLUGIN_PAGE_INVESTMENT));
    GtkWidget* top = (priv && priv->root_widget) ? gtk_widget_get_toplevel(priv->root_widget) : nullptr;
    show_investment_help_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
}

static GtkWidget*
make_tree_view_scrolled(GtkTreeModel* model,
                        const std::vector<std::pair<const char*, int>>& cols,
                        const std::vector<bool>& right_align = {})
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
    GtkWidget* sw = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(sw), tv);
    return sw;
}

} // namespace

G_DEFINE_TYPE_WITH_PRIVATE(GncPluginPageInvestment, gnc_plugin_page_investment, GNC_TYPE_PLUGIN_PAGE)

#define GNC_PLUGIN_PAGE_INVESTMENT_GET_PRIVATE(o) \
    ((GncPluginPageInvestmentPrivate*)gnc_plugin_page_investment_get_instance_private(GNC_PLUGIN_PAGE_INVESTMENT(o)))

static void gnc_plugin_page_investment_finalize(GObject* object);
static GtkWidget* gnc_plugin_page_investment_create_widget(GncPluginPage* plugin_page);
static void gnc_plugin_page_investment_destroy_widget(GncPluginPage* plugin_page);
static void gnc_plugin_page_investment_save_page(GncPluginPage*, GKeyFile*, const gchar*) {}
static GncPluginPage* gnc_plugin_page_investment_recreate_page(GtkWidget*, GKeyFile*, const gchar*)
{
    return gnc_plugin_page_investment_new();
}

static void
gnc_plugin_page_investment_class_init(GncPluginPageInvestmentClass* klass)
{
    GObjectClass* object_class = G_OBJECT_CLASS(klass);
    GncPluginPageClass* gnc_plugin_class = GNC_PLUGIN_PAGE_CLASS(klass);

    object_class->finalize = gnc_plugin_page_investment_finalize;

    gnc_plugin_class->tab_icon = GNC_ICON_BUDGET;
    gnc_plugin_class->plugin_name = GNC_PLUGIN_PAGE_INVESTMENT_NAME;
    gnc_plugin_class->create_widget = gnc_plugin_page_investment_create_widget;
    gnc_plugin_class->destroy_widget = gnc_plugin_page_investment_destroy_widget;
    gnc_plugin_class->save_page = gnc_plugin_page_investment_save_page;
    gnc_plugin_class->recreate_page = gnc_plugin_page_investment_recreate_page;
}

static void
gnc_plugin_page_investment_init(GncPluginPageInvestment* page)
{
    auto* priv = GNC_PLUGIN_PAGE_INVESTMENT_GET_PRIVATE(page);
    priv->owner_page = page;
    priv->state = new InvestmentPageState();
    load_settings(priv->state);
    gnc_plugin_page_add_book(GNC_PLUGIN_PAGE(page), gnc_get_current_book());
}

static void
gnc_plugin_page_investment_finalize(GObject* object)
{
    g_return_if_fail(GNC_IS_PLUGIN_PAGE_INVESTMENT(object));
    auto* page = GNC_PLUGIN_PAGE_INVESTMENT(object);
    auto* priv = GNC_PLUGIN_PAGE_INVESTMENT_GET_PRIVATE(page);
    delete priv->state;
    priv->state = nullptr;
    G_OBJECT_CLASS(gnc_plugin_page_investment_parent_class)->finalize(object);
}

static GtkWidget*
gnc_plugin_page_investment_create_widget(GncPluginPage* plugin_page)
{
    auto* page = GNC_PLUGIN_PAGE_INVESTMENT(plugin_page);
    auto* priv = GNC_PLUGIN_PAGE_INVESTMENT_GET_PRIVATE(page);
    if (priv->root_widget)
        return priv->root_widget;

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(root), 8);
    priv->root_widget = root;

    // Header bar
    GtkWidget* tbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* title = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(title), _("<b>Investment Allocation, Fee Drag &amp; Tax-Lots</b>"));
    gtk_box_pack_start(GTK_BOX(tbar), title, FALSE, FALSE, 4);

    GtkWidget* btn_help = gtk_button_new_with_label(_("Help (F1)"));
    g_signal_connect(btn_help, "clicked", G_CALLBACK(on_investment_help_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_help, FALSE, FALSE, 0);

    GtkWidget* btn_refresh = gtk_button_new_with_label(_("Refresh from Book"));
    gtk_style_context_add_class(gtk_widget_get_style_context(btn_refresh), "suggested-action");
    g_signal_connect(btn_refresh, "clicked", G_CALLBACK(on_refresh_investment), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_refresh, FALSE, FALSE, 0);

    GtkWidget* btn_targets = gtk_button_new_with_label(_("Edit Targets"));
    g_signal_connect(btn_targets, "clicked", G_CALLBACK(on_edit_targets_clicked), priv);
    gtk_box_pack_end(GTK_BOX(tbar), btn_targets, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(root), tbar, FALSE, FALSE, 0);

    // 5 KPI Cards
    GtkWidget* kpi_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous(GTK_BOX(kpi_row), TRUE);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Portfolio Value"), &priv->lbl_kpi_value), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Unrealized Gain / Loss"), &priv->lbl_kpi_gain), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Fee Drag (ER + 12m)"), &priv->lbl_kpi_fees), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Tax Location Split"), &priv->lbl_kpi_buckets), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(kpi_row), make_kpi_card(_("Harvestable Losses"), &priv->lbl_kpi_harvest), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), kpi_row, FALSE, FALSE, 2);

    // Notebook
    GtkWidget* nb = gtk_notebook_new();
    gtk_box_pack_start(GTK_BOX(root), nb, TRUE, TRUE, 0);

    // Tab 1: Allocation & Drift
    GtkWidget* tab_alloc = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_alloc), 6);
    GtkWidget* alloc_da = gtk_drawing_area_new();
    gtk_widget_set_size_request(alloc_da, -1, 240);
    priv->alloc_area = GTK_DRAWING_AREA(alloc_da);
    g_signal_connect(alloc_da, "draw", G_CALLBACK(on_draw_allocation), priv);
    gtk_box_pack_start(GTK_BOX(tab_alloc), alloc_da, FALSE, FALSE, 0);

    priv->alloc_store = gtk_list_store_new(6,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* alloc_sw = make_tree_view_scrolled(
        GTK_TREE_MODEL(priv->alloc_store),
        {{"Asset Class", 0}, {"Market Value", 1}, {"Actual %", 2}, {"Target %", 3}, {"Drift %", 4}, {"Rebalance Action", 5}},
        {false, true, true, true, true, false});
    gtk_box_pack_start(GTK_BOX(tab_alloc), alloc_sw, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_alloc, gtk_label_new(_("Allocation & Drift")));

    // Tab 2: Holdings
    priv->holdings_store = gtk_list_store_new(11,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_DOUBLE, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* hold_sw = make_tree_view_scrolled(
        GTK_TREE_MODEL(priv->holdings_store),
        {{"Account", 0}, {"Symbol", 1}, {"Asset Class", 2}, {"Tax Bucket", 3},
         {"Shares", 4}, {"Price", 5}, {"Market Value", 6}, {"Cost Basis", 7},
         {"Unrealized G/L", 8}, {"Weight %", 9}, {"ER (bps)", 10}},
        {false, false, false, false, true, true, true, true, true, true, true});
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), hold_sw, gtk_label_new(_("Holdings")));

    // Tab 3: Tax Lots & Harvesting
    GtkWidget* tab_lots = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_lots), 6);
    GtkWidget* lot_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(lot_bar), gtk_label_new(_("Filter:")), FALSE, FALSE, 0);
    priv->combo_lot_filter = GTK_COMBO_BOX_TEXT(gtk_combo_box_text_new());
    gtk_combo_box_text_append_text(priv->combo_lot_filter, _("All Open Lots"));
    gtk_combo_box_text_append_text(priv->combo_lot_filter, _("Taxable Only"));
    gtk_combo_box_text_append_text(priv->combo_lot_filter, _("Harvest Candidates"));
    gtk_combo_box_text_append_text(priv->combo_lot_filter, _("Short-Term (< 1 yr)"));
    gtk_combo_box_set_active(GTK_COMBO_BOX(priv->combo_lot_filter), 0);
    g_signal_connect(priv->combo_lot_filter, "changed", G_CALLBACK(on_lot_filter_changed), priv);
    gtk_box_pack_start(GTK_BOX(lot_bar), GTK_WIDGET(priv->combo_lot_filter), FALSE, FALSE, 0);

    GtkWidget* lot_sum = gtk_label_new("");
    gtk_widget_set_halign(lot_sum, GTK_ALIGN_START);
    priv->lbl_lot_summary = GTK_LABEL(lot_sum);
    gtk_box_pack_start(GTK_BOX(lot_bar), lot_sum, TRUE, TRUE, 8);
    gtk_box_pack_start(GTK_BOX(tab_lots), lot_bar, FALSE, FALSE, 0);

    priv->lot_store = gtk_list_store_new(11,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_INT, G_TYPE_STRING, G_TYPE_DOUBLE, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* lot_sw = make_tree_view_scrolled(
        GTK_TREE_MODEL(priv->lot_store),
        {{"Account", 0}, {"Symbol", 1}, {"Lot", 2}, {"Opened", 3},
         {"Days", 4}, {"Term", 5}, {"Shares", 6}, {"Cost Basis", 7},
         {"Market Value", 8}, {"Unrealized G/L", 9}, {"Status", 10}},
        {false, false, false, false, true, false, true, true, true, true, false});
    gtk_box_pack_start(GTK_BOX(tab_lots), lot_sw, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_lots, gtk_label_new(_("Tax Lots & Harvesting")));

    // Tab 4: Fee Drag Analyzer
    GtkWidget* tab_fees = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(tab_fees), 6);
    GtkWidget* fee_sum = gtk_label_new("");
    gtk_widget_set_halign(fee_sum, GTK_ALIGN_START);
    priv->lbl_fee_summary = GTK_LABEL(fee_sum);
    gtk_box_pack_start(GTK_BOX(tab_fees), fee_sum, FALSE, FALSE, 2);

    priv->fee_store = gtk_list_store_new(7,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* fee_sw = make_tree_view_scrolled(
        GTK_TREE_MODEL(priv->fee_store),
        {{"Source / Symbol", 0}, {"Account", 1}, {"Market Value", 2}, {"ER (bps)", 3},
         {"Est. Annual ER", 4}, {"12m Ledger Fees", 5}, {"Total Annual Drag", 6}},
        {false, false, true, true, true, true, true});
    gtk_box_pack_start(GTK_BOX(tab_fees), fee_sw, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), tab_fees, gtk_label_new(_("Fee Drag Analyzer")));

    g_object_set_data(G_OBJECT(plugin_page), "gnc-page-help-fn",
                      reinterpret_cast<gpointer>(on_investment_f1_help));

    gtk_widget_show_all(root);
    load_book_data(priv);
    populate_ui_from_state(priv);
    return root;
}

static void
gnc_plugin_page_investment_destroy_widget(GncPluginPage* plugin_page)
{
    auto* page = GNC_PLUGIN_PAGE_INVESTMENT(plugin_page);
    auto* priv = GNC_PLUGIN_PAGE_INVESTMENT_GET_PRIVATE(page);
    if (priv->root_widget)
    {
        if (priv->alloc_store) g_object_unref(priv->alloc_store);
        if (priv->holdings_store) g_object_unref(priv->holdings_store);
        if (priv->lot_store) g_object_unref(priv->lot_store);
        if (priv->fee_store) g_object_unref(priv->fee_store);
        priv->alloc_store = nullptr;
        priv->holdings_store = nullptr;
        priv->lot_store = nullptr;
        priv->fee_store = nullptr;
        priv->alloc_area = nullptr;
        priv->root_widget = nullptr;
    }
}

extern "C" GncPluginPage*
gnc_plugin_page_investment_new(void)
{
    auto* page = GNC_PLUGIN_PAGE_INVESTMENT(g_object_new(GNC_TYPE_PLUGIN_PAGE_INVESTMENT, nullptr));
    g_object_set(G_OBJECT(page), "page-name", _("Investments & Tax-Lots"), nullptr);
    return GNC_PLUGIN_PAGE(page);
}
