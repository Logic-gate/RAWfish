/* cardplace.h -- where the Rolapoid's card and the picture in it go in the
 * viewfinder (patch 0707). The whole card, as large as fits in the image's
 * place, upright as the photo will be: the phone held flat, the card stands
 * across the place and is smaller. */
#ifndef CARDPLACE_H
#define CARDPLACE_H

#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include "../sailfish/rolapoid_card.h"

struct CardPlace {
    QRectF card;          /* the card                                        */
    QRectF window;        /* the square of the picture in it                 */
    qreal scale = 1;      /* place's pixels per pixel of the frame           */
};
/* centre, area: the place, in the sensor's orientation; source: the part of
 * the frame shown; quarter: the quarter turns clockwise that bring the
 * sensor's picture upright (photoRotation / 90). */
inline CardPlace cardPlace(const QPointF &centre, const QSizeF &area, const QSizeF &source, int quarter)
{
    static const int up[4][2] = { { 0, -1 }, { -1, 0 }, { 0, 1 }, { 1, 0 } };    /* the photo's up, on the sensor */
    const int q = ((quarter % 4) + 4) % 4;
    const qreal cw = q & 1 ? CARD_H : CARD_W, ch = q & 1 ? CARD_W : CARD_H;
    const qreal s = qMin(area.width() / cw, area.height() / ch);
    const qreal side = CARD_PIC * s, rise = (CARD_H / 2.0 - CARD_TOP - CARD_PIC / 2.0) * s;   /* the picture sits above the middle */
    const QPointF w(centre.x() + up[q][0] * rise, centre.y() + up[q][1] * rise);
    CardPlace p;
    p.card = QRectF(centre.x() - cw * s / 2, centre.y() - ch * s / 2, cw * s, ch * s);
    p.window = QRectF(w.x() - side / 2, w.y() - side / 2, side, side);
    p.scale = side / qMax<qreal>(1, qMin(source.width(), source.height()));
    return p;
}
/* v, an offset from the centre, after the item's turn on the screen (degrees clockwise). */
inline QPointF turned(const QPointF &v, int degrees)
{
    switch (((degrees % 360) + 360) % 360) {
    case 90:  return QPointF(-v.y(), v.x());
    case 180: return QPointF(-v.x(), -v.y());
    case 270: return QPointF(v.y(), -v.x());
    default:  return v;
    }
}

#endif
