/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef VIKTOOLS_H
#define VIKTOOLS_H

#include <QVariantList>

#include <KisActionPlugin.h>

class QLabel;
class KisViewManager;

class VikToolsPlugin : public KisActionPlugin
{
    Q_OBJECT
public:
    VikToolsPlugin(QObject *parent, const QVariantList &);

private:
    void updateTimerLabel();

    KisViewManager *m_viewManager = nullptr;
    QLabel *m_timerLabel = nullptr;
};

#endif
