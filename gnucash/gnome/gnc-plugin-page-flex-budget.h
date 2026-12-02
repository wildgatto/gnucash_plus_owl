/********************************************************************
 * gnc-plugin-page-flex-budget.h -- Flex, Fixed & Rollover          *
 * Budgeting page for GnuCash.                                      *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#ifndef __GNC_PLUGIN_PAGE_FLEX_BUDGET_H
#define __GNC_PLUGIN_PAGE_FLEX_BUDGET_H

#include <gtk/gtk.h>
#include "gnc-plugin-page.h"

G_BEGIN_DECLS

#define GNC_TYPE_PLUGIN_PAGE_FLEX_BUDGET            (gnc_plugin_page_flex_budget_get_type ())
#define GNC_PLUGIN_PAGE_FLEX_BUDGET(obj)            (G_TYPE_CHECK_INSTANCE_CAST ((obj), GNC_TYPE_PLUGIN_PAGE_FLEX_BUDGET, GncPluginPageFlexBudget))
#define GNC_PLUGIN_PAGE_FLEX_BUDGET_CLASS(klass)    (G_TYPE_CHECK_CLASS_CAST ((klass), GNC_TYPE_PLUGIN_PAGE_FLEX_BUDGET, GncPluginPageFlexBudgetClass))
#define GNC_IS_PLUGIN_PAGE_FLEX_BUDGET(obj)         (G_TYPE_CHECK_INSTANCE_TYPE ((obj), GNC_TYPE_PLUGIN_PAGE_FLEX_BUDGET))
#define GNC_IS_PLUGIN_PAGE_FLEX_BUDGET_CLASS(klass) (G_TYPE_CHECK_CLASS_TYPE ((klass), GNC_TYPE_PLUGIN_PAGE_FLEX_BUDGET))
#define GNC_PLUGIN_PAGE_FLEX_BUDGET_GET_CLASS(obj)  (G_TYPE_INSTANCE_GET_CLASS ((obj), GNC_TYPE_PLUGIN_PAGE_FLEX_BUDGET, GncPluginPageFlexBudgetClass))

#define GNC_PLUGIN_PAGE_FLEX_BUDGET_NAME "GncPluginPageFlexBudget"

typedef struct
{
    GncPluginPage gnc_plugin_page;
} GncPluginPageFlexBudget;

typedef struct
{
    GncPluginPageClass gnc_plugin_page;
} GncPluginPageFlexBudgetClass;

GType gnc_plugin_page_flex_budget_get_type (void);

GncPluginPage *gnc_plugin_page_flex_budget_new (void);

G_END_DECLS

#endif /* __GNC_PLUGIN_PAGE_FLEX_BUDGET_H */
