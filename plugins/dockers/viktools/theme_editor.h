/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef VIK_THEME_EDITOR_H
#define VIK_THEME_EDITOR_H

class QWidget;

namespace VikTheme
{
/// Applies the saved interface colors and keeps them when Krita changes its theme
void install();
/// Opens the color settings
void edit(QWidget *parent);
}

#endif
