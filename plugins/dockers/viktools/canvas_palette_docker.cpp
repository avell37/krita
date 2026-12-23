/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *
 *  A small palette that belongs to one drawing and is saved inside its .kra file.
 */
#include <QColorDialog>
#include <QContextMenuEvent>
#include <QDockWidget>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMenu>
#include <QPointer>
#include <QToolButton>
#include <QVector>

#include <kpluginfactory.h>

#include <KisDocument.h>
#include <KisViewManager.h>
#include <KoCanvasBase.h>
#include <KoColor.h>
#include <KoDockFactoryBase.h>
#include <KoDockRegistry.h>
#include <KoDocumentInfo.h>
#include <kis_canvas_resource_provider.h>
#include <kis_mainwindow_observer.h>

namespace
{
const int cellCount = 20;
const int columns = 5;
const char *const paletteKey = "vik-palette";

class CanvasPaletteDock : public QDockWidget, public KisMainwindowObserver
{
public:
    CanvasPaletteDock()
        : QDockWidget(QStringLiteral("Палитра холста"))
    {
        QWidget *page = new QWidget(this);
        QGridLayout *grid = new QGridLayout(page);
        grid->setSpacing(3);
        grid->setContentsMargins(4, 4, 4, 4);
        for (int i = 0; i < cellCount; ++i) {
            QToolButton *cell = new QToolButton(page);
            cell->setMinimumSize(28, 28);
            cell->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            cell->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(cell, &QToolButton::clicked, this, [this, i]() { use(i); });
            connect(cell, &QToolButton::customContextMenuRequested, this, [this, i](const QPoint &pos) {
                showMenu(i, m_cells[i]->mapToGlobal(pos));
            });
            grid->addWidget(cell, i / columns, i % columns);
            m_cells << cell;
        }
        grid->setRowStretch(cellCount / columns, 1);
        setWidget(page);
        refresh();
    }

    QString observerName() override
    {
        return "CanvasPaletteDock";
    }

    void setViewManager(KisViewManager *viewManager) override
    {
        m_viewManager = viewManager;
    }

    void setCanvas(KoCanvasBase *canvas) override
    {
        Q_UNUSED(canvas)
        refresh();
    }

    void unsetCanvas() override
    {
        refresh();
    }

private:
    KisDocument *document() const
    {
        return m_viewManager ? m_viewManager->document() : nullptr;
    }

    // one string per cell, an empty string is an empty cell
    QStringList load() const
    {
        QStringList colors;
        if (KisDocument *doc = document()) {
            const QJsonArray array =
                QJsonDocument::fromJson(doc->documentInfo()->aboutInfo(paletteKey).toUtf8()).array();
            for (const QJsonValue &value : array) {
                colors << value.toString();
            }
        }
        while (colors.size() < cellCount) {
            colors << QString();
        }
        return colors;
    }

    void store(int index, const QString &color)
    {
        KisDocument *doc = document();
        if (!doc) {
            return;
        }
        QStringList colors = load();
        colors[index] = color;
        doc->documentInfo()->setAboutInfo(
            paletteKey, QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(colors)).toJson(QJsonDocument::Compact)));
        doc->setModified(true); // so Krita asks to save the file
        refresh();
    }

    QString foreground() const
    {
        return m_viewManager->canvasResourceProvider()->fgColor().toXML();
    }

    void use(int index)
    {
        if (!document()) {
            return;
        }
        const QString color = load()[index];
        if (color.isEmpty()) {
            store(index, foreground());
        } else {
            m_viewManager->canvasResourceProvider()->slotSetFGColor(KoColor::fromXML(color));
        }
    }

    void showMenu(int index, const QPoint &globalPos)
    {
        if (!document()) {
            return;
        }
        QMenu menu;
        QAction *current = menu.addAction(QStringLiteral("Записать текущий цвет кисти"));
        QAction *choose = menu.addAction(QStringLiteral("Выбрать цвет…"));
        QAction *clear = menu.addAction(QStringLiteral("Очистить ячейку"));
        QAction *chosen = menu.exec(globalPos);
        if (chosen == current) {
            store(index, foreground());
        } else if (chosen == choose) {
            const QColor color = QColorDialog::getColor(Qt::white, this);
            if (color.isValid()) {
                KoColor koColor;
                koColor.fromQColor(color);
                store(index, koColor.toXML());
            }
        } else if (chosen == clear) {
            store(index, QString());
        }
    }

    void refresh()
    {
        const QStringList colors = load();
        for (int i = 0; i < m_cells.size(); ++i) {
            if (colors[i].isEmpty()) {
                m_cells[i]->setStyleSheet("border: 1px dashed gray; background: transparent;");
                m_cells[i]->setToolTip(QStringLiteral("Пусто. Щелчок — записать цвет кисти"));
            } else {
                const QColor color = KoColor::fromXML(colors[i]).toQColor();
                m_cells[i]->setStyleSheet(QString("border: 1px solid black; background-color: %1;").arg(color.name()));
                m_cells[i]->setToolTip(QStringLiteral("%1. Щелчок — взять, правая кнопка — изменить").arg(color.name()));
            }
        }
    }

    QPointer<KisViewManager> m_viewManager;
    QVector<QToolButton *> m_cells;
};

class CanvasPaletteDockFactory : public KoDockFactoryBase
{
public:
    QString id() const override
    {
        return "CanvasPaletteDocker";
    }

    QDockWidget *createDockWidget() override
    {
        CanvasPaletteDock *dock = new CanvasPaletteDock;
        dock->setObjectName(id());
        return dock;
    }

    DockPosition defaultDockPosition() const override
    {
        return DockRight;
    }
};
}

class CanvasPalettePlugin : public QObject
{
    Q_OBJECT
public:
    CanvasPalettePlugin(QObject *parent, const QVariantList &)
        : QObject(parent)
    {
        KoDockRegistry::instance()->add(new CanvasPaletteDockFactory);
    }
};

K_PLUGIN_FACTORY_WITH_JSON(CanvasPaletteFactory, "kritacanvaspalettedocker.json",
                           registerPlugin<CanvasPalettePlugin>();)

#include "canvas_palette_docker.moc"
