#ifndef SRC_CATEGORIES_H_
#define SRC_CATEGORIES_H_

#include <QStringList>

namespace hajimi {
// One catalog for entry forms, category budgets, and service validation.
inline const QStringList& EntryCategories() {
  static const QStringList categories = {QStringLiteral("餐饮"),     QStringLiteral("生活"),
                                         QStringLiteral("居住"),     QStringLiteral("交通"),
                                         QStringLiteral("公共补贴"), QStringLiteral("其他")};
  return categories;
}
}  // namespace hajimi

#endif  // SRC_CATEGORIES_H_
