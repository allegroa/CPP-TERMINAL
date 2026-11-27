#include "ui/hud_frame.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QVBoxLayout>

namespace cpp_terminal::ui {

HudFrame::HudFrame(const QString& title, QWidget* content, QWidget* parent)
    : QFrame(parent) {
    setAttribute(Qt::WA_TranslucentBackground, true);

    layout_ = new QVBoxLayout(this);
    layout_->setContentsMargins(10, 8, 10, 10);
    layout_->setSpacing(6);

    auto* header_row = new QHBoxLayout();
    header_row->setContentsMargins(2, 0, 2, 0);
    header_row->setSpacing(6);

    auto* led = new QLabel(QStringLiteral("◆"), this);
    led->setStyleSheet(QStringLiteral("color: #00E5FF; font-size: 9pt; background: transparent;"));
    header_row->addWidget(led);

    title_label_ = new QLabel(title.toUpper(), this);
    title_label_->setStyleSheet(
        QStringLiteral("color: #33F6FF; font-family: 'Consolas', monospace; "
                       "font-size: 9pt; font-weight: bold; letter-spacing: 1.5px; background: transparent;"));
    header_row->addWidget(title_label_);
    header_row->addStretch(1);

    layout_->addLayout(header_row);

    if (content != nullptr) {
        content->setParent(this);
        layout_->addWidget(content, 1);
    }
}

void HudFrame::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);

    const QRectF r = rect().adjusted(1, 1, -2, -2);

    // Vetro scuro traslucido per lasciare intravedere lo sfondo animato blu elettrico
    p.fillRect(r, QColor(4, 12, 24, 185));

    // Bordo sottile blu elettrico
    p.setPen(QPen(QColor(0, 175, 255, 85), 1.0));
    p.drawRect(r);

    // Corner brackets L-shaped ciano luminescente ai 4 angoli
    p.setPen(QPen(QColor(0, 229, 255, 220), 2.0));
    const double b = 12.0;
    const double x0 = r.left();
    const double y0 = r.top();
    const double x1 = r.right();
    const double y1 = r.bottom();

    // Alto-sinistra
    p.drawLine(QPointF(x0, y0), QPointF(x0 + b, y0));
    p.drawLine(QPointF(x0, y0), QPointF(x0, y0 + b));
    // Alto-destra
    p.drawLine(QPointF(x1 - b, y0), QPointF(x1, y0));
    p.drawLine(QPointF(x1, y0), QPointF(x1, y0 + b));
    // Basso-sinistra
    p.drawLine(QPointF(x0, y1 - b), QPointF(x0, y1));
    p.drawLine(QPointF(x0, y1), QPointF(x0 + b, y1));
    // Basso-destra
    p.drawLine(QPointF(x1 - b, y1), QPointF(x1, y1));
    p.drawLine(QPointF(x1, y1 - b), QPointF(x1, y1));
}

}  // namespace cpp_terminal::ui
