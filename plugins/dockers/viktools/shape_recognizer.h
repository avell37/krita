/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *
 *  Turns a hand drawn stroke into a regular geometric shape.
 */
#ifndef VIK_SHAPE_RECOGNIZER_H
#define VIK_SHAPE_RECOGNIZER_H

#include <QLineF>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QTransform>
#include <QVector>
#include <QtMath>

#include <algorithm>

namespace VikShapes
{
struct Shape {
    enum Type { None, Line, Arc, Ellipse, Polygon };
    Type type = None;
    bool proportional = false; // a circle or a square
    QPainterPath path;         // around (0, 0), not rotated
    QPointF center;
    qreal angle = 0;           // degrees
    qreal scaleX = 1;
    qreal scaleY = 1;

    QTransform transform() const
    {
        QTransform t;
        t.translate(center.x(), center.y());
        t.rotate(angle);
        t.scale(scaleX, scaleY);
        return t;
    }
};

inline qreal dist(const QPointF &a, const QPointF &b)
{
    return QLineF(a, b).length();
}

inline qreal segmentDistance(const QPointF &p, const QPointF &a, const QPointF &b)
{
    const QPointF ab = b - a;
    const qreal len2 = QPointF::dotProduct(ab, ab);
    const qreal t = len2 > 0 ? qBound(0.0, QPointF::dotProduct(p - a, ab) / len2, 1.0) : 0.0;
    return dist(p, a + t * ab);
}

/// Ramer-Douglas-Peucker: keeps only the points where the stroke turns
inline void simplify(const QVector<QPointF> &points, int from, int to, qreal tolerance, QVector<QPointF> &out)
{
    qreal worst = 0;
    int index = -1;
    for (int i = from + 1; i < to; ++i) {
        const qreal d = segmentDistance(points[i], points[from], points[to]);
        if (d > worst) {
            worst = d;
            index = i;
        }
    }
    if (index >= 0 && worst > tolerance) {
        simplify(points, from, index, tolerance, out);
        simplify(points, index, to, tolerance, out);
    } else {
        out << points[to];
    }
}

inline QVector<QPointF> corners(const QVector<QPointF> &points, qreal size)
{
    // start at the point farthest from the middle: it is most likely a real corner
    QPointF middle;
    for (const QPointF &p : points) {
        middle += p;
    }
    middle /= points.size();
    int start = 0;
    for (int i = 1; i < points.size(); ++i) {
        if (dist(points[i], middle) > dist(points[start], middle)) {
            start = i;
        }
    }
    QVector<QPointF> loop;
    for (int i = 0; i <= points.size(); ++i) {
        loop << points[(start + i) % points.size()];
    }
    int opposite = 0;
    for (int i = 1; i < loop.size(); ++i) {
        if (dist(loop[i], loop[0]) > dist(loop[opposite], loop[0])) {
            opposite = i;
        }
    }
    QVector<QPointF> result{loop[0]};
    simplify(loop, 0, opposite, size * 0.06, result);
    simplify(loop, opposite, loop.size() - 1, size * 0.06, result);
    result.removeLast(); // the same as the first one

    // drop doubled and almost straight vertices
    bool changed = true;
    while (changed && result.size() > 3) {
        changed = false;
        for (int i = 0; i < result.size(); ++i) {
            const QPointF a = result[(i + result.size() - 1) % result.size()];
            const QPointF b = result[i];
            const QPointF c = result[(i + 1) % result.size()];
            qreal turn = QLineF(a, b).angleTo(QLineF(b, c));
            turn = qMin(turn, 360 - turn);
            if (turn < 25 || dist(a, b) < size * 0.1) {
                result.removeAt(i);
                changed = true;
                break;
            }
        }
    }
    return result;
}

inline Shape polygonShape(const QVector<QPointF> &vertices)
{
    Shape shape;
    shape.type = Shape::Polygon;
    QPolygonF polygon(vertices);
    shape.center = polygon.boundingRect().center();
    polygon.translate(-shape.center);
    shape.path.addPolygon(polygon);
    shape.path.closeSubpath();
    return shape;
}

inline Shape recognize(const QVector<QPointF> &stroke)
{
    Shape shape;
    if (stroke.size() < 3) {
        return shape;
    }

    // equal distances between points, so slow parts of the stroke don't weigh more
    qreal length = 0;
    for (int i = 1; i < stroke.size(); ++i) {
        length += dist(stroke[i - 1], stroke[i]);
    }
    if (length < 10) {
        return shape;
    }
    QPainterPath raw(stroke.first());
    for (int i = 1; i < stroke.size(); ++i) {
        raw.lineTo(stroke[i]);
    }
    const int samples = 96;
    QVector<QPointF> points;
    for (int i = 0; i < samples; ++i) {
        points << raw.pointAtPercent(raw.percentAtLength(length * i / (samples - 1)));
    }

    const QPointF first = points.first();
    const QPointF last = points.last();
    const QRectF box = QPolygonF(points).boundingRect();
    const qreal size = qSqrt(box.width() * box.width() + box.height() * box.height());

    if (dist(first, last) > length * 0.18) {
        // an open stroke: a line or an arc
        qreal deviation = 0;
        for (const QPointF &p : points) {
            deviation = qMax(deviation, segmentDistance(p, first, last));
        }
        if (deviation < dist(first, last) * 0.07) {
            shape.type = Shape::Line;
            shape.center = (first + last) / 2;
            shape.path.moveTo(first - shape.center);
            shape.path.lineTo(last - shape.center);
            return shape;
        }
        const QPointF mid = points[samples / 2];
        const qreal d = 2 * (first.x() * (mid.y() - last.y()) + mid.x() * (last.y() - first.y())
                             + last.x() * (first.y() - mid.y()));
        if (qAbs(d) < 1e-6) {
            return shape;
        }
        auto sq = [](const QPointF &p) { return QPointF::dotProduct(p, p); };
        const QPointF c((sq(first) * (mid.y() - last.y()) + sq(mid) * (last.y() - first.y())
                         + sq(last) * (first.y() - mid.y())) / d,
                        (sq(first) * (last.x() - mid.x()) + sq(mid) * (first.x() - last.x())
                         + sq(last) * (mid.x() - first.x())) / d);
        const qreal radius = dist(c, first);
        qreal sweep = 0;
        qreal previous = QLineF(c, first).angle();
        for (const QPointF &p : points) {
            if (qAbs(dist(c, p) - radius) > radius * 0.12) {
                return shape; // a free curve, it is left as drawn
            }
            const qreal a = QLineF(c, p).angle();
            qreal step = a - previous;
            if (step > 180) step -= 360;
            if (step < -180) step += 360;
            sweep += step;
            previous = a;
        }
        shape.type = Shape::Arc;
        shape.center = c;
        const QRectF circle(-radius, -radius, 2 * radius, 2 * radius);
        const qreal startAngle = QLineF(c, first).angle();
        shape.path.arcMoveTo(circle, startAngle);
        shape.path.arcTo(circle, startAngle, sweep);
        return shape;
    }

    // a closed stroke: try an ellipse first
    QPointF middle;
    for (const QPointF &p : points) {
        middle += p;
    }
    middle /= points.size();
    qreal xx = 0, yy = 0, xy = 0;
    for (const QPointF &p : points) {
        const QPointF q = p - middle;
        xx += q.x() * q.x();
        yy += q.y() * q.y();
        xy += q.x() * q.y();
    }
    const qreal axis = qRadiansToDegrees(0.5 * qAtan2(2 * xy, xx - yy));
    const QTransform unrotate = QTransform().rotate(-axis);
    QPolygonF turned;
    for (const QPointF &p : points) {
        turned << unrotate.map(p - middle);
    }
    const QRectF extent = turned.boundingRect();
    const qreal a = extent.width() / 2;
    const qreal b = extent.height() / 2;
    qreal ellipseError = 1;
    if (a > 2 && b > 2) {
        ellipseError = 0;
        for (const QPointF &p : turned) {
            const QPointF q = p - extent.center();
            ellipseError += qAbs(qSqrt(q.x() * q.x() / (a * a) + q.y() * q.y() / (b * b)) - 1);
        }
        ellipseError /= turned.size();
    }

    const QVector<QPointF> vertices = corners(points, size);
    const bool looksRound = ellipseError < 0.075 && vertices.size() != 3;

    if (looksRound || vertices.size() > 8) {
        shape.type = Shape::Ellipse;
        shape.center = QTransform().rotate(axis).map(extent.center()) + middle;
        shape.angle = axis;
        qreal rx = a, ry = b;
        if (qMin(a, b) / qMax(a, b) > 0.84) {
            rx = ry = (a + b) / 2;
            shape.angle = 0;
            shape.proportional = true;
        }
        shape.path.addEllipse(QPointF(), rx, ry);
        return shape;
    }

    if (vertices.size() == 4) {
        bool rectangle = true;
        for (int i = 0; i < 4; ++i) {
            const qreal turn = QLineF(vertices[i], vertices[(i + 1) % 4])
                                   .angleTo(QLineF(vertices[(i + 1) % 4], vertices[(i + 2) % 4]));
            const qreal t = qMin(turn, 360 - turn);
            rectangle &= t > 65 && t < 115;
        }
        if (rectangle) {
            // the smallest box around the stroke, turned along one of its sides
            qreal bestArea = -1, bestAngle = 0;
            QRectF best;
            for (int i = 0; i < 4; ++i) {
                const qreal angle = QLineF(QPointF(), vertices[(i + 1) % 4] - vertices[i]).angle() * -1;
                const QRectF r = QTransform().rotate(-angle).map(QPolygonF(points)).boundingRect();
                if (bestArea < 0 || r.width() * r.height() < bestArea) {
                    bestArea = r.width() * r.height();
                    bestAngle = angle;
                    best = r;
                }
            }
            while (bestAngle > 45) { bestAngle -= 90; best = QTransform().rotate(-90).mapRect(best); }
            while (bestAngle <= -45) { bestAngle += 90; best = QTransform().rotate(90).mapRect(best); }
            if (qAbs(bestAngle) < 6) {
                best = box;
                bestAngle = 0;
            }
            qreal w = best.width(), h = best.height();
            if (qMin(w, h) / qMax(w, h) > 0.85) {
                w = h = (w + h) / 2;
                shape.proportional = true;
            }
            shape.type = Shape::Polygon;
            shape.angle = bestAngle;
            shape.center = bestAngle == 0 ? best.center() : QTransform().rotate(bestAngle).map(best.center());
            shape.path.addRect(-w / 2, -h / 2, w, h);
            return shape;
        }
    }

    if (vertices.size() >= 3) {
        return polygonShape(vertices);
    }
    return shape;
}
}

#endif
