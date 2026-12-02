/********************************************************************
 * gnc-plugin-page-dashboard.h -- Unified Home Dashboard, Cairo     *
 * Cashflow Sankey, and Subscription / Bill Radar page for GnuCash. *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#ifndef __GNC_PLUGIN_PAGE_DASHBOARD_H
#define __GNC_PLUGIN_PAGE_DASHBOARD_H

#include <gtk/gtk.h>
#include "gnc-plugin-page.h"

G_BEGIN_DECLS

#define GNC_TYPE_PLUGIN_PAGE_DASHBOARD            (gnc_plugin_page_dashboard_get_type ())
#define GNC_PLUGIN_PAGE_DASHBOARD(obj)            (G_TYPE_CHECK_INSTANCE_CAST ((obj), GNC_TYPE_PLUGIN_PAGE_DASHBOARD, GncPluginPageDashboard))
#define GNC_PLUGIN_PAGE_DASHBOARD_CLASS(klass)    (G_TYPE_CHECK_CLASS_CAST ((klass), GNC_TYPE_PLUGIN_PAGE_DASHBOARD, GncPluginPageDashboardClass))
#define GNC_IS_PLUGIN_PAGE_DASHBOARD(obj)         (G_TYPE_CHECK_INSTANCE_TYPE ((obj), GNC_TYPE_PLUGIN_PAGE_DASHBOARD))
#define GNC_IS_PLUGIN_PAGE_DASHBOARD_CLASS(klass) (G_TYPE_CHECK_CLASS_TYPE ((klass), GNC_TYPE_PLUGIN_PAGE_DASHBOARD))
#define GNC_PLUGIN_PAGE_DASHBOARD_GET_CLASS(obj)  (G_TYPE_INSTANCE_GET_CLASS ((obj), GNC_TYPE_PLUGIN_PAGE_DASHBOARD, GncPluginPageDashboardClass))

#define GNC_PLUGIN_PAGE_DASHBOARD_NAME "GncPluginPageDashboard"

typedef struct
{
    GncPluginPage gnc_plugin_page;
} GncPluginPageDashboard;

typedef struct
{
    GncPluginPageClass gnc_plugin_page;
} GncPluginPageDashboardClass;

GType gnc_plugin_page_dashboard_get_type (void);

GncPluginPage *gnc_plugin_page_dashboard_new (void);

G_END_DECLS

#endif /* __GNC_PLUGIN_PAGE_DASHBOARD_H */
