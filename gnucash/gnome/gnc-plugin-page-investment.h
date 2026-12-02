/********************************************************************
 * gnc-plugin-page-investment.h -- Investment Allocation, Fee Drag, *
 * and Tax-Lot / Harvesting Dashboard page for GnuCash.             *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#ifndef __GNC_PLUGIN_PAGE_INVESTMENT_H
#define __GNC_PLUGIN_PAGE_INVESTMENT_H

#include <gtk/gtk.h>
#include "gnc-plugin-page.h"

G_BEGIN_DECLS

#define GNC_TYPE_PLUGIN_PAGE_INVESTMENT            (gnc_plugin_page_investment_get_type ())
#define GNC_PLUGIN_PAGE_INVESTMENT(obj)            (G_TYPE_CHECK_INSTANCE_CAST ((obj), GNC_TYPE_PLUGIN_PAGE_INVESTMENT, GncPluginPageInvestment))
#define GNC_PLUGIN_PAGE_INVESTMENT_CLASS(klass)    (G_TYPE_CHECK_CLASS_CAST ((klass), GNC_TYPE_PLUGIN_PAGE_INVESTMENT, GncPluginPageInvestmentClass))
#define GNC_IS_PLUGIN_PAGE_INVESTMENT(obj)         (G_TYPE_CHECK_INSTANCE_TYPE ((obj), GNC_TYPE_PLUGIN_PAGE_INVESTMENT))
#define GNC_IS_PLUGIN_PAGE_INVESTMENT_CLASS(klass) (G_TYPE_CHECK_CLASS_TYPE ((klass), GNC_TYPE_PLUGIN_PAGE_INVESTMENT))
#define GNC_PLUGIN_PAGE_INVESTMENT_GET_CLASS(obj)  (G_TYPE_INSTANCE_GET_CLASS ((obj), GNC_TYPE_PLUGIN_PAGE_INVESTMENT, GncPluginPageInvestmentClass))

#define GNC_PLUGIN_PAGE_INVESTMENT_NAME "GncPluginPageInvestment"

typedef struct
{
    GncPluginPage gnc_plugin_page;
} GncPluginPageInvestment;

typedef struct
{
    GncPluginPageClass gnc_plugin_page;
} GncPluginPageInvestmentClass;

GType gnc_plugin_page_investment_get_type (void);

GncPluginPage *gnc_plugin_page_investment_new (void);

G_END_DECLS

#endif /* __GNC_PLUGIN_PAGE_INVESTMENT_H */
