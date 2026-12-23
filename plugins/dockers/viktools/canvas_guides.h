/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef VIK_CANVAS_GUIDES_H
#define VIK_CANVAS_GUIDES_H

class KisViewManager;

/**
 * Things edited right on the canvas: rulers, the mirror axis and QuickShape.
 * The brush tool gets the rulers and the mirror axis through properties of the application.
 */
namespace VikGuides
{
/// Connects the actions of the window
void addView(KisViewManager *viewManager);

void addRuler(KisViewManager *viewManager);
void removeRulers(KisViewManager *viewManager);
void setRulersVisible(KisViewManager *viewManager, bool visible);
void setMirror(KisViewManager *viewManager, bool enabled);
void resetMirror(KisViewManager *viewManager);
void setQuickShape(bool enabled);
bool quickShape();
void setQuickShapeDelay(KisViewManager *viewManager);
}

#endif
