/********************************************************************
 * gnc-plugin-page-smart-rules.h -- Smart Rules Manager & Optional  *
 * Local Ollama QFX Categorizer page for GnuCash + Owl.             *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#ifndef __GNC_PLUGIN_PAGE_SMART_RULES_H
#define __GNC_PLUGIN_PAGE_SMART_RULES_H

#include <gtk/gtk.h>
#include "gnc-plugin-page.h"

G_BEGIN_DECLS

#define GNC_TYPE_PLUGIN_PAGE_SMART_RULES            (gnc_plugin_page_smart_rules_get_type ())
#define GNC_PLUGIN_PAGE_SMART_RULES(obj)            (G_TYPE_CHECK_INSTANCE_CAST ((obj), GNC_TYPE_PLUGIN_PAGE_SMART_RULES, GncPluginPageSmartRules))
#define GNC_PLUGIN_PAGE_SMART_RULES_CLASS(klass)    (G_TYPE_CHECK_CLASS_CAST ((klass), GNC_TYPE_PLUGIN_PAGE_SMART_RULES, GncPluginPageSmartRulesClass))
#define GNC_IS_PLUGIN_PAGE_SMART_RULES(obj)         (G_TYPE_CHECK_INSTANCE_TYPE ((obj), GNC_TYPE_PLUGIN_PAGE_SMART_RULES))
#define GNC_IS_PLUGIN_PAGE_SMART_RULES_CLASS(klass) (G_TYPE_CHECK_CLASS_TYPE ((klass), GNC_TYPE_PLUGIN_PAGE_SMART_RULES))
#define GNC_PLUGIN_PAGE_SMART_RULES_GET_CLASS(obj)  (G_TYPE_INSTANCE_GET_CLASS ((obj), GNC_TYPE_PLUGIN_PAGE_SMART_RULES, GncPluginPageSmartRulesClass))

#define GNC_PLUGIN_PAGE_SMART_RULES_NAME "GncPluginPageSmartRules"

typedef struct
{
    GncPluginPage gnc_plugin_page;
} GncPluginPageSmartRules;

typedef struct
{
    GncPluginPageClass gnc_plugin_page;
} GncPluginPageSmartRulesClass;

GType gnc_plugin_page_smart_rules_get_type (void);

GncPluginPage *gnc_plugin_page_smart_rules_new (void);

/**
 * Tier-1 deterministic Smart Rules hook called by the OFX/QFX importer.
 * Cleans payee description, optionally overrides memo, and returns the
 * target counter-account name (caller frees with g_free, or NULL if none).
 */
gchar *gnc_smart_rules_apply_to_import (const gchar *raw_payee,
                                        const gchar *raw_memo,
                                        double abs_amount,
                                        gchar **out_clean_payee,
                                        gchar **out_memo_override);

G_END_DECLS

#endif /* __GNC_PLUGIN_PAGE_SMART_RULES_H */
