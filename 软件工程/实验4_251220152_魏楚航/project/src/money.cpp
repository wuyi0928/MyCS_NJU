#include "money.h"

#include <QRandomGenerator>
#include <QRegularExpression>
#include <algorithm>
#include <numeric>
#include <utility>

#include "ledger_service.h"

namespace hajimi {
qint64 ParseMoney(const QString& text, bool allow_zero) {
  static const QRegularExpression pattern("^[0-9]+(?:\\.[0-9]{1,2})?\\z");
  if (!pattern.match(text).hasMatch())
    throw DomainError("请输入最多两位小数的金额");
  const auto parts = text.split('.');
  bool ok = false;
  const qint64 whole = parts[0].toLongLong(&ok);
  if (!ok || whole > 1000000)
    throw DomainError("金额不能超过100万元");
  const qint64 fraction = parts.size() == 2 ? parts[1].leftJustified(2, '0').toLongLong() : 0;
  const qint64 cents = whole * 100 + fraction;
  if (cents > 100000000 || (!allow_zero && cents == 0))
    throw DomainError("金额必须大于零且不超过100万元");
  return cents;
}

QString FormatMoney(qint64 cents) {
  // Avoid negating INT64_MIN, even though transaction amounts are bounded.
  const quint64 magnitude = cents < 0 ? quint64(-(cents + 1)) + 1 : quint64(cents);
  return QString(cents < 0 ? "-" : "") + QString::number(magnitude / 100) + "." +
         QString::number(magnitude % 100).rightJustified(2, '0');
}

QVector<qint64> SplitEqually(qint64 cents, int count) {
  if (cents < 0 || count < 1 || count > 10000)
    throw DomainError("分摊金额或人数不合法");
  QVector<qint64> result(count, cents / count);
  QVector<int> order(count);
  std::iota(order.begin(), order.end(), 0);
  // Partial Fisher-Yates gives each participant at most one remainder cent.
  const int remainder = static_cast<int>(cents % count);
  for (int i = 0; i < remainder; ++i) {
    const int selected = QRandomGenerator::system()->bounded(i, count);
    std::swap(order[i], order[selected]);
    ++result[order[i]];
  }
  return result;
}
}  // namespace hajimi
