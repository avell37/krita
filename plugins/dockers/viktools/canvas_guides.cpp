/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "canvas_guides.h"

#include <QApplication>
#include <QCursor>
#include <QElapsedTimer>
#include <QHash>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QTabletEvent>
#include <QTimer>

#include <kconfiggroup.h>
#include <ksharedconfig.h>

#include <KisView.h>
#include <KisViewManager.h>
#include <KisMainWindow.h>
#include <canvas/kis_canvas_decoration.h>
#include <kactioncollection.h>
#include <kis_canvas2.h>
#include <kis_canvas_resource_provider.h>
#include <kis_coordinates_converter.h>
#include <kis_image.h>
#include <tool/kis_figure_painting_tool_helper.h>

#include "shape_recognizer.h"

namespace
{
const qreal handleRadius = 11; // screen pixels

struct Ruler {
    QPointF center; // image pixels
    qreal angle = 0;
};

struct Guides {
    QVector<Ruler> rulers;
    bool rulersVisible = true;
    bool mirror = false;
    Ruler axis;
};

KConfigGroup config()
{
    return KSharedConfig::openConfig()->group("VikGuides");
}

QPointF direction(qreal degrees)
{
    return QPointF(qCos(qDegreesToRadians(degrees)), qSin(qDegreesToRadians(degrees)));
}

qreal snapped(qreal degrees, bool snap)
{
    return snap ? qRound(degrees / 15) * 15.0 : degrees;
}

class Manager : public QObject
{
public:
    static Manager *instance()
    {
        static Manager *manager = new Manager;
        return manager;
    }

    QHash<KisImage *, Guides> guides;
    bool quickShape = config().readEntry("quickShape", true);

    // the shape being adjusted before it is painted
    VikShapes::Shape shape;
    QPointer<KisView> shapeView;

    Guides &of(KisView *view)
    {
        KisImage *image = view->image().data();
        if (!guides.contains(image)) {
            Guides g;
            g.axis.center = QPointF(image->width() / 2.0, image->height() / 2.0);
            g.axis.angle = 90;
            guides.insert(image, g);
            connect(image, &QObject::destroyed, this, [this, image]() { guides.remove(image); });
        }
        return guides[image];
    }

    /// Tells the brush tool which rulers and mirror axis belong to the canvas being painted on
    void publish(KisView *view)
    {
        const Guides &g = of(view);
        QVariantList rulers;
        if (g.rulersVisible) {
            for (const Ruler &r : g.rulers) {
                rulers << QVariant(QLineF(r.center, r.center + 100 * direction(r.angle)));
            }
        }
        qApp->setProperty("vikRulers", rulers);
        qApp->setProperty("vikMirror", g.mirror
                              ? QVariant(QLineF(g.axis.center, g.axis.center + 100 * direction(g.axis.angle)))
                              : QVariant());
    }

    void attach(KisView *view)
    {
        if (!view || !view->canvasBase() || view->canvasBase()->decoration("vikGuides")) {
            return;
        }
        view->canvasBase()->addDecoration(KisCanvasDecorationSP(new Decoration(view)));
    }

    void update(KisView *view)
    {
        if (view && view->canvasBase()) {
            attach(view);
            publish(view);
            view->canvasBase()->updateCanvas();
        }
    }

    static QTransform toWidget(KisView *view)
    {
        return view->canvasBase()->coordinatesConverter()->imageToWidgetTransform();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        const QEvent::Type type = event->type();

        if (shape.type != VikShapes::Shape::None
            && (type == QEvent::KeyPress || type == QEvent::ShortcutOverride)) {
            return shapeKey(static_cast<QKeyEvent *>(event));
        }

        const bool press = type == QEvent::MouseButtonPress || type == QEvent::TabletPress;
        const bool move = type == QEvent::MouseMove || type == QEvent::TabletMove;
        const bool release = type == QEvent::MouseButtonRelease || type == QEvent::TabletRelease;
        if (!press && !move && !release) {
            return false;
        }

        KisView *view = viewOfCanvas(watched);
        if (!view) {
            return false;
        }

        QPointF position;
        Qt::MouseButton button = Qt::NoButton;
        Qt::KeyboardModifiers modifiers;
        if (type == QEvent::MouseButtonPress || type == QEvent::MouseMove || type == QEvent::MouseButtonRelease) {
            QMouseEvent *mouse = static_cast<QMouseEvent *>(event);
            position = mouse->localPos();
            button = mouse->button();
            modifiers = mouse->modifiers();
        } else {
            QTabletEvent *tablet = static_cast<QTabletEvent *>(event);
            position = tablet->posF();
            button = tablet->button();
            modifiers = tablet->modifiers();
        }

        bool consumed = false;
        if (press) {
            attach(view);
            publish(view);
            consumed = pressed(view, position, button);
        } else if (move) {
            consumed = moved(view, position, modifiers);
        } else {
            consumed = released(view);
        }
        if (consumed) {
            event->accept();
        }
        return consumed;
    }

private:
    enum Grab { Nothing, MoveRuler, TurnRuler, MoveAxis, TurnAxis, MoveShape, ScaleShape, TurnShape, LineStart, LineEnd, Swallow };

    class Decoration : public KisCanvasDecoration
    {
    public:
        explicit Decoration(KisView *view)
            : KisCanvasDecoration("vikGuides", view)
        {
            setVisible(true);
        }

    protected:
        void drawDecoration(QPainter &gc, const QRectF &, const KisCoordinatesConverter *converter, KisCanvas2 *) override
        {
            Manager::instance()->draw(gc, view(), converter->imageToWidgetTransform());
        }
    };

    Manager()
        : QObject(qApp)
    {
        qApp->installEventFilter(this);
    }

    static KisView *viewOfCanvas(QObject *object)
    {
        QWidget *widget = qobject_cast<QWidget *>(object);
        for (QWidget *w = widget; w; w = w->parentWidget()) {
            if (KisView *view = qobject_cast<KisView *>(w)) {
                return view->canvasBase() && view->canvasBase()->canvasWidget() == widget && view->image() ? view : nullptr;
            }
        }
        return nullptr;
    }

    static void handle(QPainter &gc, const QPointF &point, const QColor &color)
    {
        gc.setPen(QPen(Qt::white, 2));
        gc.setBrush(color);
        gc.drawEllipse(point, handleRadius - 3, handleRadius - 3);
    }

    static void drawAxis(QPainter &gc, const Ruler &ruler, const QTransform &t, const QColor &color, qreal width)
    {
        const QPointF d = direction(ruler.angle);
        const QLineF line(t.map(ruler.center - 100000 * d), t.map(ruler.center + 100000 * d));
        QColor c = color;
        c.setAlpha(150);
        gc.setPen(QPen(c, width));
        gc.drawLine(line);
    }

    /// The two handles of a ruler: move (in the middle) and rotate
    static QPointF turnHandle(const Ruler &ruler, const QTransform &t)
    {
        const QPointF center = t.map(ruler.center);
        QLineF line(center, t.map(ruler.center + direction(ruler.angle)));
        line.setLength(90);
        return line.p2();
    }

    void draw(QPainter &gc, KisView *view, const QTransform &t)
    {
        if (!view || !view->image()) {
            return;
        }
        gc.save();
        gc.setRenderHint(QPainter::Antialiasing);
        const Guides g = of(view);
        if (g.rulersVisible) {
            for (const Ruler &r : g.rulers) {
                drawAxis(gc, r, t, QColor(40, 140, 255), 5);
                handle(gc, t.map(r.center), QColor(40, 140, 255));
                handle(gc, turnHandle(r, t), QColor(255, 150, 0));
            }
        }
        if (g.mirror) {
            drawAxis(gc, g.axis, t, QColor(220, 60, 200), 2);
            handle(gc, t.map(g.axis.center), QColor(220, 60, 200));
            handle(gc, turnHandle(g.axis, t), QColor(255, 150, 0));
        }
        if (shape.type != VikShapes::Shape::None && shapeView == view) {
            const QPainterPath path = (shape.transform() * t).map(shape.path);
            gc.setBrush(Qt::NoBrush);
            gc.setPen(QPen(Qt::white, 3));
            gc.drawPath(path);
            gc.setPen(QPen(QColor(0, 150, 90), 1.5, Qt::DashLine));
            gc.drawPath(path);
            const QColor green(0, 150, 90);
            QString hint = QStringLiteral("Enter — нарисовать, Esc — вернуть штрих");
            if (shape.type == VikShapes::Shape::Line) {
                handle(gc, path.elementAt(0), green);
                handle(gc, path.elementAt(1), green);
                handle(gc, path.pointAtPercent(0.5), green);
                const QLineF line = QLineF(shape.transform().map(QPointF(shape.path.elementAt(0))),
                                           shape.transform().map(QPointF(shape.path.elementAt(1))));
                hint += QStringLiteral("\nдлина %1 px, угол %2°, N — ввести точно")
                            .arg(qRound(line.length())).arg(qRound(line.angle()));
            } else {
                for (const QPointF &corner : scaleHandles(t)) {
                    handle(gc, corner, green);
                }
                handle(gc, t.map(shape.center), green);
                handle(gc, rotateHandle(t), QColor(255, 150, 0));
            }
            const QRectF text = QRectF(path.boundingRect().left(), path.boundingRect().bottom() + 16, 420, 40);
            gc.setPen(Qt::black);
            gc.drawText(text.translated(1, 1), Qt::AlignLeft, hint);
            gc.setPen(Qt::white);
            gc.drawText(text, Qt::AlignLeft, hint);
        }
        gc.restore();
    }

    QVector<QPointF> scaleHandles(const QTransform &t) const
    {
        const QRectF box = shape.path.boundingRect();
        const QTransform m = shape.transform() * t;
        return {m.map(box.topLeft()), m.map(box.topRight()), m.map(box.bottomRight()), m.map(box.bottomLeft())};
    }

    QPointF rotateHandle(const QTransform &t) const
    {
        const QRectF box = shape.path.boundingRect();
        const QTransform m = shape.transform() * t;
        const QPointF top = m.map(QPointF(box.center().x(), box.top()));
        QLineF out(m.map(box.center()), top);
        out.setLength(out.length() + 35);
        return out.p2();
    }

    static bool near(const QPointF &a, const QPointF &b)
    {
        return QLineF(a, b).length() <= handleRadius;
    }

    bool pressed(KisView *view, const QPointF &position, Qt::MouseButton button)
    {
        const QTransform t = toWidget(view);
        const QPointF image = t.inverted().map(position);
        Guides &g = of(view);

        if (m_grab != Nothing) {
            return true; // the mouse event synthesized after the tablet one
        }
        if (shape.type != VikShapes::Shape::None && shapeView == view) {
            if (button != Qt::LeftButton) {
                return false; // panning and zooming stay available
            }
            m_grab = shapeGrab(t, position);
            m_last = image;
            if (m_grab == Nothing) {
                apply();
                m_grab = Swallow;
            }
            return true;
        }

        for (int i = 0; g.rulersVisible && i < g.rulers.size(); ++i) {
            const bool onMove = near(position, t.map(g.rulers[i].center));
            if (!onMove && !near(position, turnHandle(g.rulers[i], t))) {
                continue;
            }
            if (button == Qt::RightButton) {
                removeRulerMenu(view, i);
                return true;
            }
            m_ruler = i;
            m_grab = onMove ? MoveRuler : TurnRuler;
            return true;
        }
        if (g.mirror && button == Qt::LeftButton) {
            if (near(position, t.map(g.axis.center))) {
                m_grab = MoveAxis;
                return true;
            }
            if (near(position, turnHandle(g.axis, t))) {
                m_grab = TurnAxis;
                return true;
            }
        }

        // a usual stroke: remember it for QuickShape
        m_recording = quickShape && button == Qt::LeftButton
                      && QApplication::keyboardModifiers() == Qt::NoModifier;
        if (m_recording) {
            qApp->setProperty("vikBrushStroke", false); // set by the freehand brush tool
            m_stroke = {image};
            m_anchor = position;
            m_still.start();
        }
        return false;
    }

    bool moved(KisView *view, const QPointF &position, Qt::KeyboardModifiers modifiers)
    {
        const QTransform t = toWidget(view);
        const QPointF image = t.inverted().map(position);

        if (m_recording) {
            m_stroke << image;
            if (QLineF(position, m_anchor).length() > 6) {
                m_anchor = position;
                m_still.start();
            }
            return false;
        }
        if (m_grab == Nothing) {
            return false;
        }

        Guides &g = of(view);
        const bool shift = modifiers & Qt::ShiftModifier;
        switch (m_grab) {
        case MoveRuler:
            if (m_ruler < g.rulers.size()) g.rulers[m_ruler].center = image;
            break;
        case TurnRuler:
            if (m_ruler < g.rulers.size()) {
                const QPointF d = image - g.rulers[m_ruler].center;
                g.rulers[m_ruler].angle = snapped(qRadiansToDegrees(qAtan2(d.y(), d.x())), shift);
            }
            break;
        case MoveAxis:
            g.axis.center = image;
            break;
        case TurnAxis: {
            const QPointF d = image - g.axis.center;
            g.axis.angle = snapped(qRadiansToDegrees(qAtan2(d.y(), d.x())), shift);
            break;
        }
        case MoveShape:
            shape.center += image - m_last;
            break;
        case TurnShape: {
            const QPointF now = image - shape.center;
            const QPointF before = m_last - shape.center;
            m_angle += qRadiansToDegrees(qAtan2(now.y(), now.x()) - qAtan2(before.y(), before.x()));
            shape.angle = snapped(m_angle, shift);
            break;
        }
        case ScaleShape: {
            const QTransform unrotate = QTransform().rotate(-shape.angle);
            const QPointF now = unrotate.map(image - shape.center);
            const QRectF box = shape.path.boundingRect();
            const qreal halfW = qMax(1.0, box.width() / 2), halfH = qMax(1.0, box.height() / 2);
            qreal sx = qMax(0.02, qAbs(now.x()) / halfW);
            qreal sy = qMax(0.02, qAbs(now.y()) / halfH);
            // circles and squares stay regular, the others are free; Shift switches
            if (shape.proportional != shift) {
                sx = sy = (sx + sy) / 2;
            }
            shape.scaleX = sx;
            shape.scaleY = sy;
            break;
        }
        case LineStart:
        case LineEnd: {
            const QTransform m = shape.transform();
            const QPointF fixed = m.map(QPointF(shape.path.elementAt(m_grab == LineStart ? 1 : 0)));
            QLineF line(fixed, image);
            line.setAngle(snapped(line.angle(), shift));
            setLine(m_grab == LineStart ? line.p2() : line.p1(), m_grab == LineStart ? line.p1() : line.p2());
            break;
        }
        default:
            break;
        }
        m_last = image;
        publish(view);
        view->canvasBase()->updateCanvas();
        return true;
    }

    bool released(KisView *view)
    {
        if (m_grab != Nothing) {
            m_grab = Nothing;
            return true;
        }
        if (m_recording) {
            m_recording = false;
            if (qApp->property("vikBrushStroke").toBool()
                && m_still.elapsed() >= config().readEntry("delay", 500)) {
                const VikShapes::Shape found = VikShapes::recognize(m_stroke);
                if (found.type != VikShapes::Shape::None) {
                    QPointer<KisView> target(view);
                    // wait until the stroke is finished, then replace it
                    QTimer::singleShot(250, this, [this, target, found]() { replaceStroke(target, found); });
                }
            }
        }
        return false;
    }

    static void trigger(KisView *view, const QString &name)
    {
        if (QAction *action = view->viewManager()->actionCollection()->action(name)) {
            action->trigger();
        }
    }

    void replaceStroke(KisView *view, const VikShapes::Shape &found)
    {
        if (!view) {
            return;
        }
        trigger(view, "edit_undo");
        shape = found;
        shapeView = view;
        m_angle = shape.angle;
        view->canvasBase()->updateCanvas();
    }

    void finishShape()
    {
        KisView *view = shapeView;
        shape = VikShapes::Shape();
        shapeView = nullptr;
        m_grab = Nothing;
        if (view) {
            view->canvasBase()->updateCanvas();
        }
    }

    /// Paints the shape with the current brush on the active layer
    void apply()
    {
        KisView *view = shapeView;
        if (view && view->currentNode() && view->currentNode()->isEditable()) {
            publish(view);
            KisFigurePaintingToolHelper helper(kundo2_noi18n("QuickShape"), view->image(), view->currentNode(),
                                               view->viewManager()->canvasResourceProvider()->resourceManager(),
                                               KisToolShapeUtils::StrokeStyleForeground,
                                               KisToolShapeUtils::FillStyleNone);
            const QPainterPath path = shape.transform().map(shape.path);
            helper.paintPainterPath(path);
            const QVariant mirror = qApp->property("vikMirror");
            if (mirror.isValid()) {
                const QLineF axis = mirror.toLineF();
                QTransform reflect;
                reflect.translate(axis.x1(), axis.y1());
                reflect.rotate(-axis.angle());
                reflect.scale(1, -1);
                reflect.rotate(axis.angle());
                reflect.translate(-axis.x1(), -axis.y1());
                helper.paintPainterPath(reflect.map(path));
            }
        }
        finishShape();
    }

    Grab shapeGrab(const QTransform &t, const QPointF &position) const
    {
        const QTransform m = shape.transform() * t;
        if (shape.type == VikShapes::Shape::Line) {
            const QPointF a = m.map(QPointF(shape.path.elementAt(0)));
            const QPointF b = m.map(QPointF(shape.path.elementAt(1)));
            if (near(position, a)) return LineStart;
            if (near(position, b)) return LineEnd;
            if (near(position, (a + b) / 2)) return MoveShape;
            return Nothing;
        }
        if (near(position, rotateHandle(t))) return TurnShape;
        for (const QPointF &corner : scaleHandles(t)) {
            if (near(position, corner)) return ScaleShape;
        }
        if (near(position, t.map(shape.center)) || m.map(shape.path).contains(position)) return MoveShape;
        return Nothing;
    }

    void setLine(const QPointF &from, const QPointF &to)
    {
        shape.center = (from + to) / 2;
        shape.angle = 0;
        shape.scaleX = shape.scaleY = 1;
        QPainterPath path(from - shape.center);
        path.lineTo(to - shape.center);
        shape.path = path;
    }

    bool shapeKey(QKeyEvent *event)
    {
        const int key = event->key();
        const bool ours = key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Escape
                          || (key == Qt::Key_N && shape.type == VikShapes::Shape::Line);
        if (!ours || !shapeView || QApplication::activeModalWidget()) {
            return false;
        }
        if (event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        if (key == Qt::Key_Escape) {
            trigger(shapeView, "edit_redo"); // bring the hand drawn stroke back
            finishShape();
        } else if (key == Qt::Key_N) {
            const QTransform m = shape.transform();
            QLineF line(m.map(QPointF(shape.path.elementAt(0))), m.map(QPointF(shape.path.elementAt(1))));
            bool ok = false;
            const double length = QInputDialog::getDouble(shapeView, QStringLiteral("Линия"), QStringLiteral("Длина, px:"),
                                                          line.length(), 1, 100000, 0, &ok);
            if (!ok) return true;
            const double angle = QInputDialog::getDouble(shapeView, QStringLiteral("Линия"), QStringLiteral("Угол, °:"),
                                                         line.angle(), 0, 360, 1, &ok);
            if (!ok) return true;
            line.setAngle(angle);
            line.setLength(length);
            setLine(line.p1(), line.p2());
            shapeView->canvasBase()->updateCanvas();
        } else {
            apply();
        }
        return true;
    }

    void removeRulerMenu(KisView *view, int index)
    {
        m_grab = Swallow;
        QPointer<KisView> target(view);
        QTimer::singleShot(0, this, [this, target, index]() {
            m_grab = Nothing;
            if (!target) return;
            QMenu menu;
            QAction *remove = menu.addAction(QStringLiteral("Удалить эту линейку"));
            if (menu.exec(QCursor::pos()) == remove && index < of(target).rulers.size()) {
                of(target).rulers.removeAt(index);
                update(target);
            }
        });
    }

    Grab m_grab = Nothing;
    int m_ruler = 0;
    QPointF m_last;
    qreal m_angle = 0;
    bool m_recording = false;
    QVector<QPointF> m_stroke;
    QPointF m_anchor;
    QElapsedTimer m_still;
};
}

static KisView *activeView(KisViewManager *viewManager)
{
    KisMainWindow *window = viewManager->mainWindow();
    return window ? window->activeView() : nullptr;
}

void VikGuides::addView(KisViewManager *)
{
    Manager::instance();
}

void VikGuides::addRuler(KisViewManager *viewManager)
{
    KisView *view = activeView(viewManager);
    if (!view || !view->image()) {
        return;
    }
    Guides &g = Manager::instance()->of(view);
    Ruler ruler;
    // in the middle of what is visible now
    const QRectF visible = view->canvasBase()->canvasWidget()->rect();
    ruler.center = Manager::toWidget(view).inverted().map(visible.center() + QPointF(0, 40 * g.rulers.size()));
    g.rulers << ruler;
    g.rulersVisible = true;
    Manager::instance()->update(view);
}

void VikGuides::removeRulers(KisViewManager *viewManager)
{
    if (KisView *view = activeView(viewManager)) {
        Manager::instance()->of(view).rulers.clear();
        Manager::instance()->update(view);
    }
}

void VikGuides::setRulersVisible(KisViewManager *viewManager, bool visible)
{
    if (KisView *view = activeView(viewManager)) {
        Manager::instance()->of(view).rulersVisible = visible;
        Manager::instance()->update(view);
    }
}

void VikGuides::setMirror(KisViewManager *viewManager, bool enabled)
{
    if (KisView *view = activeView(viewManager)) {
        Manager::instance()->of(view).mirror = enabled;
        Manager::instance()->update(view);
    }
}

void VikGuides::resetMirror(KisViewManager *viewManager)
{
    if (KisView *view = activeView(viewManager)) {
        Guides &g = Manager::instance()->of(view);
        g.axis.center = QPointF(view->image()->width() / 2.0, view->image()->height() / 2.0);
        g.axis.angle = 90;
        Manager::instance()->update(view);
    }
}

void VikGuides::setQuickShape(bool enabled)
{
    Manager::instance()->quickShape = enabled;
    config().writeEntry("quickShape", enabled);
}

bool VikGuides::quickShape()
{
    return Manager::instance()->quickShape;
}

void VikGuides::setQuickShapeDelay(KisViewManager *viewManager)
{
    bool ok = false;
    const int delay = QInputDialog::getInt(viewManager->mainWindowAsQWidget(), QStringLiteral("QuickShape"),
                                           QStringLiteral("Сколько держать стилус неподвижно, мс:"),
                                           config().readEntry("delay", 500), 150, 3000, 50, &ok);
    if (ok) {
        config().writeEntry("delay", delay);
    }
}
