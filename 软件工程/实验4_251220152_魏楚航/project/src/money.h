#ifndef SRC_MONEY_H_
#define SRC_MONEY_H_
#include <QString>
#include <QVector>

namespace hajimi {
// Strict decimal input, never floating point rounding. Max 1,000,000 yuan.
qint64 ParseMoney(const QString& text, bool allow_zero = false);
QString FormatMoney(qint64 cents);
// Non-replacement random remainder allocation. Persist returned shares once.
QVector<qint64> SplitEqually(qint64 cents, int count);
}  // namespace hajimi
#endif  // SRC_MONEY_H_
