#include "tire_progress.h"

#include <QPainter>
#include <algorithm>
#include <cmath>

namespace hajimi {
TireProgress::TireProgress(QWidget* parent) : QWidget(parent) {
  setMinimumSize(100, 30);
  setMaximumHeight(38);
}

void TireProgress::setRatio(double ratio) {
  ratio_ = std::clamp(ratio, 0.0, 1.0);
  setAccessibleName(QStringLiteral("进度 %1%").arg(ratio * 100, 0, 'f', 1));
  update();
}

QSize TireProgress::sizeHint() const { return {250, 32}; }

void TireProgress::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  const double radius = 9.0;
  const double start = radius + 2;
  const double length = std::max(1.0, width() - 2 * start);
  const double center_y = height() / 2.0;
  const double wheel_x = start + length * ratio_;
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor("#dbe2e5"));
  painter.drawRoundedRect(QRectF(start, center_y - 3, length, 6), 3, 3);
  painter.setBrush(QColor("#00d2be"));
  painter.drawRoundedRect(QRectF(start, center_y - 3, length * ratio_, 6), 3, 3);
  painter.setPen(QPen(QColor("#424a50"), 1));
  painter.setBrush(QColor("#14191c"));
  painter.drawEllipse(QPointF(wheel_x, center_y), radius, radius);
  const QColor compound = ratio_ < 0.4   ? QColor("#f5f5f0")
                          : ratio_ < 0.8 ? QColor("#ffd52a")
                                         : QColor("#f0444e");
  painter.setBrush(QColor("#181d20"));
  painter.setPen(QPen(compound, 2));
  painter.drawEllipse(QPointF(wheel_x, center_y), 6.5, 6.5);
  painter.setPen(QPen(QColor("#b9c6cc"), 1));
  for (int i = 0; i < 8; ++i) {
    const double angle = i * 3.141592653589793 / 4;
    painter.drawLine(QPointF(wheel_x + 2 * std::cos(angle), center_y + 2 * std::sin(angle)),
                     QPointF(wheel_x + 4.5 * std::cos(angle), center_y + 4.5 * std::sin(angle)));
  }
  painter.setBrush(QColor("#9caab2"));
  painter.drawEllipse(QPointF(wheel_x, center_y), 1.8, 1.8);
}
}  // namespace hajimi
