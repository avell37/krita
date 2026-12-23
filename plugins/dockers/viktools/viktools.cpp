/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *
 *  Personal tools: black and white preview, drawing timer, quick menu, interface colors.
 */
#include "viktools.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEvent>
#include <QHash>
#include <QLabel>
#include <QStatusBar>
#include <QTimer>

#include <kconfiggroup.h>
#include <kpluginfactory.h>
#include <ksharedconfig.h>

#include <KisDocument.h>
#include <KisMainWindow.h>
#include <KisPart.h>
#include <KisView.h>
#include <KisViewManager.h>
#include <KoDocumentInfo.h>
#include <kis_action.h>
#include <kis_canvas2.h>

#include "canvas_guides.h"
#include "quick_menu.h"
#include "theme_editor.h"

K_PLUGIN_FACTORY_WITH_JSON(VikToolsFactory, "kritaviktools.json", registerPlugin<VikToolsPlugin>();)

namespace
{
const char *const timeKey = "vik-drawing-time";

/**
 * Counts the time of real work on a document: a second is counted only while Krita is the active
 * application and the user has touched the mouse, stylus or keyboard during the last minute.
 */
class DrawingTimer : public QObject
{
public:
    static DrawingTimer *instance()
    {
        static DrawingTimer *timer = new DrawingTimer;
        return timer;
    }

    int total(KisDocument *document)
    {
        return state(document).total;
    }

    int session(KisDocument *document)
    {
        return state(document).session;
    }

    void count(KisDocument *document)
    {
        State &s = state(document);
        ++s.total;
        ++s.session;
        document->documentInfo()->setAboutInfo(timeKey, QString::number(s.total));
        // a copy outside of the file, so the time isn't lost when a file is closed without saving
        if (s.total % 10 == 0) {
            const QString key = backupKey(document);
            if (!key.isEmpty()) {
                KConfigGroup group = KSharedConfig::openConfig()->group("VikTimer");
                group.writeEntry(key, s.total);
                group.sync();
            }
        }
    }

    bool working() const
    {
        return qApp->applicationState() == Qt::ApplicationActive
               && m_lastInput.isValid() && m_lastInput.elapsed() < 60000;
    }

protected:
    bool eventFilter(QObject *, QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseMove:
        case QEvent::TabletPress:
        case QEvent::TabletMove:
        case QEvent::KeyPress:
        case QEvent::Wheel:
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
            m_lastInput.start();
            break;
        default:
            break;
        }
        return false;
    }

private:
    struct State {
        int total = 0;
        int session = 0;
    };

    DrawingTimer()
        : QObject(qApp)
    {
        qApp->installEventFilter(this);
    }

    static QString backupKey(KisDocument *document)
    {
        const QString path = document->localFilePath();
        if (path.isEmpty()) {
            return QString();
        }
        return QString::fromLatin1(QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Md5).toHex());
    }

    State &state(KisDocument *document)
    {
        auto it = m_states.find(document);
        if (it == m_states.end()) {
            State s;
            s.total = document->documentInfo()->aboutInfo(timeKey).toInt();
            const QString key = backupKey(document);
            if (!key.isEmpty()) {
                s.total = qMax(s.total, KSharedConfig::openConfig()->group("VikTimer").readEntry(key, 0));
            }
            connect(document, &QObject::destroyed, this, [this, document]() { m_states.remove(document); });
            it = m_states.insert(document, s);
        }
        return it.value();
    }

    QHash<QObject *, State> m_states;
    QElapsedTimer m_lastInput;
};

QString formatTime(int seconds)
{
    return QString("%1:%2:%3").arg(seconds / 3600)
        .arg(seconds / 60 % 60, 2, 10, QLatin1Char('0'))
        .arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

void refreshCanvases()
{
    Q_FOREACH (const QPointer<KisMainWindow> &window, KisPart::instance()->mainWindows()) {
        if (!window) {
            continue;
        }
        Q_FOREACH (QWidget *widget, window->findChildren<QWidget *>()) {
            if (KisView *view = qobject_cast<KisView *>(widget)) {
                if (view->canvasBase()) {
                    view->canvasBase()->updateCanvas();
                }
            }
        }
    }
}
}

VikToolsPlugin::VikToolsPlugin(QObject *parent, const QVariantList &)
    : KisActionPlugin(parent)
    , m_viewManager(qobject_cast<KisViewManager *>(parent))
{
    if (!m_viewManager) {
        return;
    }

    KisAction *grayscale = createAction("vik_grayscale");
    grayscale->setChecked(qApp->property("vikGrayscale").toBool());
    connect(grayscale, &QAction::toggled, this, [](bool enabled) {
        qApp->setProperty("vikGrayscale", enabled);
        refreshCanvases();
    });

    KisAction *quickMenu = createAction("vik_quick_menu");
    connect(quickMenu, &QAction::triggered, this, [this]() { VikQuickMenu::popup(m_viewManager); });
    // the action must work even though it is not placed in a menu or a toolbar
    m_viewManager->mainWindowAsQWidget()->addAction(quickMenu);

    KisAction *quickMenuEditor = createAction("vik_quick_menu_editor");
    connect(quickMenuEditor, &QAction::triggered, this, [this]() { VikQuickMenu::edit(m_viewManager); });

    KisAction *themeEditor = createAction("vik_theme_editor");
    connect(themeEditor, &QAction::triggered, this,
            [this]() { VikTheme::edit(m_viewManager->mainWindowAsQWidget()); });
    VikTheme::install();

    VikGuides::addView(m_viewManager);
    auto on = [this](const char *name, std::function<void(bool)> callback) {
        KisAction *action = createAction(name);
        connect(action, &QAction::triggered, this, callback);
        return action;
    };
    on("vik_ruler_add", [this](bool) { VikGuides::addRuler(m_viewManager); });
    on("vik_ruler_visible", [this](bool v) { VikGuides::setRulersVisible(m_viewManager, v); })->setChecked(true);
    on("vik_ruler_clear", [this](bool) { VikGuides::removeRulers(m_viewManager); });
    on("vik_mirror", [this](bool v) { VikGuides::setMirror(m_viewManager, v); });
    on("vik_mirror_reset", [this](bool) { VikGuides::resetMirror(m_viewManager); });
    on("vik_quickshape", [](bool v) { VikGuides::setQuickShape(v); })->setChecked(VikGuides::quickShape());
    on("vik_quickshape_delay", [this](bool) { VikGuides::setQuickShapeDelay(m_viewManager); });

    DrawingTimer::instance();
    QTimer *tick = new QTimer(this);
    connect(tick, &QTimer::timeout, this, &VikToolsPlugin::updateTimerLabel);
    tick->start(1000);
}

void VikToolsPlugin::updateTimerLabel()
{
    KisMainWindow *window = m_viewManager->mainWindow();
    if (!window) {
        return;
    }
    if (!m_timerLabel) {
        m_timerLabel = new QLabel(window);
        m_timerLabel->setContentsMargins(8, 0, 8, 0);
        window->statusBar()->addPermanentWidget(m_timerLabel);
    }

    KisDocument *document = m_viewManager->document();
    m_timerLabel->setVisible(document);
    if (!document) {
        return;
    }
    DrawingTimer *timer = DrawingTimer::instance();
    if (window->isActiveWindow() && timer->working()) {
        timer->count(document);
    }
    m_timerLabel->setText(QStringLiteral("⏱ %1  (сейчас %2)")
                              .arg(formatTime(timer->total(document)), formatTime(timer->session(document))));
}

#include "viktools.moc"
