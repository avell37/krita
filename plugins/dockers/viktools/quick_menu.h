/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef VIK_QUICK_MENU_H
#define VIK_QUICK_MENU_H

class KisViewManager;

namespace VikQuickMenu
{
/// Shows the radial menu at the cursor
void popup(KisViewManager *viewManager);
/// Opens the menu editor
void edit(KisViewManager *viewManager);
}

#endif
