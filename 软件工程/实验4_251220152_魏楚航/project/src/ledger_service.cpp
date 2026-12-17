#include "ledger_service.h"

#include <QCryptographicHash>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLibrary>
#include <QMap>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>
#include <cmath>
#include <limits>

#include "categories.h"
#include "money.h"
#ifdef Q_OS_WIN
// bcrypt.h requires the Windows type declarations before it.
// clang-format off
#include <windows.h>
#include <bcrypt.h>
// clang-format on
#endif

namespace hajimi {
namespace {
constexpr int kPasswordIterations = 600000;
constexpr qint64 kMaximumCents = 100000000;

void Require(bool condition, const QString& message) {
  if (!condition)
    throw DomainError(message);
}

QString Text(const QJsonObject& object, const QString& key) { return object.value(key).toString(); }

qint64 Integer(const QJsonObject& object, const QString& key, qint64 fallback = 0) {
  const auto value = object.value(key);
  if (value.isUndefined())
    return fallback;
  Require(value.isDouble(), "整数参数无效：" + key);
  const double number = value.toDouble();
  Require(std::isfinite(number) && std::floor(number) == number &&
              std::abs(number) <= 9007199254740991.0,
          "整数参数超出安全范围：" + key);
  return value.toInteger();
}

QString Month(const QJsonObject& args) {
  const QString month = Text(args, "month");
  const auto date = QDate::fromString(month + "-01", Qt::ISODate);
  Require(date.isValid() && date.toString("yyyy-MM") == month, "月份格式应为yyyy-MM");
  return month;
}

QString Today() { return QDate::currentDate().toString(Qt::ISODate); }
QString Timestamp() { return QDateTime::currentDateTime().toString(Qt::ISODateWithMs); }
QString Json(const QJsonObject& object) {
  return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}
QJsonObject Object(const QString& json) { return QJsonDocument::fromJson(json.toUtf8()).object(); }

QByteArray RandomBytes(int size) {
  QByteArray bytes(size, Qt::Uninitialized);
  for (int i = 0; i < size; ++i)
    bytes[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
  return bytes;
}

QByteArray DerivePassword(const QByteArray& password, const QByteArray& salt, int rounds) {
#ifdef Q_OS_WIN
  // Resolve Windows CNG dynamically: no extra linker dependency for the core.
  static QLibrary library("bcrypt");
  const auto open = reinterpret_cast<decltype(&BCryptOpenAlgorithmProvider)>(
      library.resolve("BCryptOpenAlgorithmProvider"));
  const auto derive =
      reinterpret_cast<decltype(&BCryptDeriveKeyPBKDF2)>(library.resolve("BCryptDeriveKeyPBKDF2"));
  const auto close = reinterpret_cast<decltype(&BCryptCloseAlgorithmProvider)>(
      library.resolve("BCryptCloseAlgorithmProvider"));
  if (open && derive && close) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    Require(open(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) >= 0,
            "无法初始化密码保护");
    QByteArray output(32, Qt::Uninitialized);
    const auto result =
        derive(algorithm, reinterpret_cast<PUCHAR>(const_cast<char*>(password.constData())),
               ULONG(password.size()),
               reinterpret_cast<PUCHAR>(const_cast<char*>(salt.constData())), ULONG(salt.size()),
               rounds, reinterpret_cast<PUCHAR>(output.data()), ULONG(output.size()), 0);
    close(algorithm, 0);
    Require(result >= 0, "密码保护计算失败");
    return output;
  }
#endif
  // RFC 8018, one SHA256 block (32 bytes); all iterations are persisted per user.
  QByteArray block = salt;
  block.append(QByteArray::fromHex("00000001"));
  QByteArray previous =
      QMessageAuthenticationCode::hash(block, password, QCryptographicHash::Sha256);
  QByteArray result = previous;
  for (int iteration = 1; iteration < rounds; ++iteration) {
    previous = QMessageAuthenticationCode::hash(previous, password, QCryptographicHash::Sha256);
    for (int byte = 0; byte < result.size(); ++byte)
      result[byte] = static_cast<char>(result[byte] ^ previous[byte]);
  }
  return result;
}

bool ConstantEqual(const QByteArray& left, const QByteArray& right) {
  unsigned int different = unsigned(left.size() ^ right.size());
  const int length = static_cast<int>(qMin(left.size(), right.size()));
  for (int i = 0; i < length; ++i)
    different |= static_cast<unsigned char>(left[i] ^ right[i]);
  return different == 0;
}

QString CsvCell(QString value) {
  // Excel treats these prefixes as formulas even inside quoted CSV cells.
  if (!value.isEmpty() && QString("=+-@\t\r").contains(value.front()))
    value.prepend('\'');
  value.replace('"', "\"\"");
  return '"' + value + '"';
}
}  // namespace

class LedgerService::Impl {
 public:
  explicit Impl(const QString& path) {
    connection_ = QUuid::createUuid().toString();
    database_ = QSqlDatabase::addDatabase("QSQLITE", connection_);
    try {
      Initialize(path);
    } catch (...) {
      // A failed constructor never runs ~Impl. Release Qt's named connection here.
      CloseConnection();
      throw;
    }
  }

  void Initialize(const QString& path) {
    if (path != ":memory:") {
      Require(QDir().mkpath(QFileInfo(path).absolutePath()), "无法创建数据目录");
    }
    database_.setDatabaseName(path);
    database_.setConnectOptions("QSQLITE_BUSY_TIMEOUT=5000");
    Require(database_.open(), "无法打开数据库：" + database_.lastError().text());
    Run("PRAGMA foreign_keys=ON");
    Run("PRAGMA journal_mode=WAL");
    const QStringList schema = {
        "CREATE TABLE IF NOT EXISTS users(id INTEGER PRIMARY KEY, username TEXT NOT NULL UNIQUE, "
        "password_hash BLOB NOT NULL, password_salt BLOB NOT NULL, iterations INTEGER NOT NULL)",
        "CREATE TABLE IF NOT EXISTS books(id INTEGER PRIMARY KEY, name TEXT NOT NULL)",
        "CREATE TABLE IF NOT EXISTS members(book_id INTEGER REFERENCES books(id), user_id INTEGER "
        "REFERENCES users(id), role TEXT NOT NULL CHECK(role IN ('admin','member','reader')), "
        "PRIMARY KEY(book_id,user_id))",
        "CREATE TABLE IF NOT EXISTS invites(code TEXT PRIMARY KEY, book_id INTEGER NOT NULL "
        "REFERENCES books(id), expires_at TEXT NOT NULL)",
        "CREATE TABLE IF NOT EXISTS entries(id INTEGER PRIMARY KEY, book_id INTEGER NOT NULL "
        "REFERENCES books(id), creator_id INTEGER NOT NULL REFERENCES users(id), version INTEGER "
        "NOT NULL DEFAULT 1, body TEXT NOT NULL)",
        "CREATE INDEX IF NOT EXISTS entries_book ON entries(book_id,id)",
        "CREATE TABLE IF NOT EXISTS budgets(book_id INTEGER REFERENCES books(id), month TEXT NOT "
        "NULL, category TEXT NOT NULL, cents INTEGER NOT NULL CHECK(cents>=0), PRIMARY "
        "KEY(book_id,month,category))",
        "CREATE TABLE IF NOT EXISTS settlements(id INTEGER PRIMARY KEY, book_id INTEGER NOT NULL "
        "REFERENCES books(id), month TEXT NOT NULL, status TEXT NOT NULL CHECK(status IN "
        "('active','void')), created_at TEXT NOT NULL, reason TEXT NOT NULL DEFAULT '', snapshot "
        "TEXT NOT NULL)",
        "CREATE UNIQUE INDEX IF NOT EXISTS one_active_settlement ON settlements(book_id,month) "
        "WHERE status='active'",
        "CREATE TABLE IF NOT EXISTS month_locks(book_id INTEGER REFERENCES books(id), month TEXT "
        "NOT NULL, PRIMARY KEY(book_id,month))",
        "CREATE TABLE IF NOT EXISTS requests(user_id INTEGER REFERENCES users(id), request_id TEXT "
        "NOT NULL, digest TEXT NOT NULL, response TEXT NOT NULL, PRIMARY KEY(user_id,request_id))",
        "CREATE TABLE IF NOT EXISTS logs(id INTEGER PRIMARY KEY, book_id INTEGER NOT NULL "
        "REFERENCES books(id), actor_id INTEGER NOT NULL REFERENCES users(id), created_at TEXT NOT "
        "NULL, action TEXT NOT NULL, object_id INTEGER NOT NULL, detail TEXT NOT NULL)",
        "CREATE TRIGGER IF NOT EXISTS immutable_logs_update BEFORE UPDATE ON logs BEGIN SELECT "
        "RAISE(ABORT,'logs are append-only'); END",
        "CREATE TRIGGER IF NOT EXISTS immutable_logs_delete BEFORE DELETE ON logs BEGIN SELECT "
        "RAISE(ABORT,'logs are append-only'); END"};
    for (const auto& sql : schema)
      Run(sql);
  }

  ~Impl() { CloseConnection(); }

  void CloseConnection() {
    database_.close();
    database_ = QSqlDatabase();
    QSqlDatabase::removeDatabase(connection_);
  }

  QSqlQuery Run(const QString& sql, const QVariantList& values = {}) {
    QSqlQuery query(database_);
    Require(query.prepare(sql), "数据库准备失败：" + query.lastError().text());
    for (const auto& value : values)
      query.addBindValue(value);
    Require(query.exec(), "数据库操作失败：" + query.lastError().text());
    return query;
  }

  qint64 Scalar(const QString& sql, const QVariantList& values = {}) {
    auto query = Run(sql, values);
    return query.next() ? query.value(0).toLongLong() : 0;
  }

  QString Role(qint64 book, qint64 user) {
    auto query = Run("SELECT role FROM members WHERE book_id=? AND user_id=?", {book, user});
    Require(query.next(), "你不是此账本的成员");
    return query.value(0).toString();
  }

  QJsonObject Entry(qint64 book, qint64 id) {
    auto query =
        Run("SELECT body,version,creator_id FROM entries WHERE book_id=? AND id=?", {book, id});
    Require(query.next(), "账目不存在或不属于当前账本");
    auto object = Object(query.value(0).toString());
    object["id"] = id;
    object["version"] = query.value(1).toLongLong();
    object["creator_id"] = query.value(2).toLongLong();
    return object;
  }

  QJsonArray Entries(qint64 book) {
    auto query = Run("SELECT id FROM entries WHERE book_id=? ORDER BY id DESC", {book});
    QList<qint64> ids;
    while (query.next())
      ids.append(query.value(0).toLongLong());
    QJsonArray result;
    for (qint64 id : ids)
      result.append(Entry(book, id));
    return result;
  }

  QJsonArray Members(qint64 book) {
    auto query =
        Run("SELECT u.id,u.username,m.role FROM members m JOIN users u ON u.id=m.user_id WHERE "
            "book_id=? ORDER BY u.id",
            {book});
    QJsonArray rows;
    while (query.next())
      rows.append(QJsonObject{{"id", query.value(0).toLongLong()},
                              {"username", query.value(1).toString()},
                              {"role", query.value(2).toString()}});
    return rows;
  }

  bool Locked(qint64 book, const QString& month) {
    return Scalar("SELECT COUNT(*) FROM month_locks WHERE book_id=? AND month=?", {book, month}) >
           0;
  }

  void OpenMonth(qint64 book, const QString& date) {
    Require(!Locked(book, date.left(7)), "月份已经结算并锁定；更正请使用当前未结算月的调整记录");
  }

  void Log(qint64 book, const QString& action, qint64 id, QJsonObject detail) {
    detail.remove("request_id");
    Run("INSERT INTO logs(book_id,actor_id,created_at,action,object_id,detail) VALUES(?,?,?,?,?,?)",
        {book, user_, Timestamp(), action, id, Json(detail)});
  }

  void Save(qint64 book, QJsonObject entry, qint64 expected_version) {
    const qint64 id = Integer(entry, "id");
    entry["version"] = expected_version + 1;
    auto query =
        Run("UPDATE entries SET body=?,version=version+1 WHERE book_id=? AND id=? AND version=?",
            {Json(entry), book, id, expected_version});
    Require(query.numRowsAffected() == 1, "账目已被其他操作修改，请刷新后重试");
  }

  void Version(const QJsonObject& entry, const QJsonObject& args) {
    Require(Integer(entry, "version") == Integer(args, "version", -1), "账目版本已经变化，请刷新");
  }

  void Quota(qint64 book, qint64 excluding = 0) {
    int count = 0;
    for (const auto& value : Entries(book)) {
      auto entry = value.toObject();
      if (Integer(entry, "creator_id") == user_ && Integer(entry, "id") != excluding &&
          Text(entry, "status") == "pending")
        ++count;
    }
    Require(count < 5, "每人每个账本最多同时有5笔待审账目");
  }

  enum class AdjustmentFilter { Approved, NonVoid };

  bool HasAdjustment(qint64 book, qint64 original, AdjustmentFilter filter) {
    for (const auto& value : Entries(book)) {
      auto entry = value.toObject();
      const auto status = Text(entry, "status");
      const bool matches = filter == AdjustmentFilter::Approved ? status == "approved"
                                                                : status != "void";
      if (Integer(entry, "original_id") == original && matches)
        return true;
    }
    return false;
  }

  QJsonObject BuildEntry(qint64 book, const QJsonObject& args, const QJsonObject& existing = {}) {
    QJsonObject entry;
    const qint64 original =
        existing.isEmpty() ? Integer(args, "original_id") : Integer(existing, "original_id");
    entry["kind"] = Text(args, "kind");
    entry["category"] = Text(args, "category").trimmed();
    entry["payer_id"] = Integer(args, "payer_id");
    entry["date"] = Text(args, "date");
    entry["direction"] =
        existing.isEmpty() ? Integer(args, "direction", 1) : Integer(existing, "direction", 1);
    entry["original_id"] = original;
    if (original != 0) {
      Require(Role(book, user_) == "admin", "仅管理员可以创建或重提调整");
      auto source = Entry(book, original);
      Require(Text(source, "status") == "approved" && Integer(source, "original_id") == 0,
              "调整必须关联已审核的普通原账");
      entry["kind"] = source["kind"];
      entry["category"] = source["category"];
      entry["payer_id"] = source["payer_id"];
      entry["date"] = Today();
    } else {
      Require(Integer(entry, "direction") == 1, "普通账目不能为冲减记录");
    }
    const qint64 direction = Integer(entry, "direction");
    Require(direction == 1 || direction == -1, "调整方向必须为1或-1");
    Require(Text(entry, "kind") == "income" || Text(entry, "kind") == "expense",
            "请选择收入或支出");
    Require(!Text(entry, "category").isEmpty() && Text(entry, "category").size() <= 100,
            "类别不可为空或过长");
    // Historical entries keep their original category when edited or corrected.
    // It must not become a route for creating a new arbitrary category.
    const bool preserved_category =
        !existing.isEmpty() && Text(entry, "category") == Text(existing, "category");
    Require(
        original != 0 || preserved_category || EntryCategories().contains(Text(entry, "category")),
        "请选择列表中的收支分类");
    const auto date = QDate::fromString(Text(entry, "date"), Qt::ISODate);
    Require(date.isValid() && date.toString(Qt::ISODate) == Text(entry, "date"), "账目日期无效");
    OpenMonth(book, Text(entry, "date"));
    const qint64 amount = Integer(args, "cents", -1);
    Require(amount > 0 && amount <= kMaximumCents, "金额须大于零且最多100万元");
    const QString payer_role = Role(book, Integer(entry, "payer_id"));
    // Adjustments inherit historical payer identity, including later demotions.
    Require(original != 0 || payer_role != "reader", "收付款人必须是可记账成员");
    Require(Text(args, "memo").size() <= 4000, "备注最多4000字");
    entry["cents"] = amount;
    entry["memo"] = Text(args, "memo");
    const QString split = Text(args, "split");
    Require(split == "equal" || split == "manual", "请选择均摊或手动分摊");
    const auto requested = args.value("shares").toArray();
    Require(!requested.isEmpty() && requested.size() <= 10000, "至少选择一名分摊成员");
    QSet<qint64> seen;
    QMap<qint64, QString> names;
    for (const auto& member : Members(book)) {
      const auto row = member.toObject();
      if (Text(row, "role") != "reader")
        names[Integer(row, "id")] = Text(row, "username");
    }
    QVector<qint64> amounts;
    if (split == "equal")
      amounts = SplitEqually(amount, static_cast<int>(requested.size()));
    QJsonArray shares;
    qint64 sum = 0;
    for (int i = 0; i < requested.size(); ++i) {
      const auto part = requested[i].toObject();
      const qint64 user = Integer(part, "user_id");
      Require(names.contains(user) && !seen.contains(user), "分摊成员必须可记账且不可重复");
      seen.insert(user);
      const qint64 cents = split == "equal" ? amounts[i] : Integer(part, "cents", -1);
      Require(cents >= 0 && cents <= amount, "分摊金额无效");
      sum += cents;
      shares.append(QJsonObject{{"user_id", user}, {"username", names[user]}, {"cents", cents}});
    }
    Require(sum == amount, "分摊金额之和必须等于账目金额");
    entry["shares"] = shares;
    entry["split"] = split;
    entry["status"] = "pending";
    entry["corrected"] = false;
    entry["locked"] = false;
    entry["creator_id"] = user_;
    entry["creator"] = name_;
    return entry;
  }

  qint64 Used(qint64 book, const QString& month, const QString& category) {
    qint64 result = 0;
    for (const auto& value : Entries(book)) {
      const auto entry = value.toObject();
      if (Text(entry, "kind") != "expense" || Text(entry, "date").left(7) != month ||
          (!category.isEmpty() && Text(entry, "category") != category))
        continue;
      const QString status = Text(entry, "status");
      const qint64 direction = Integer(entry, "direction", 1);
      if (status == "approved" || (status == "pending" && direction > 0)) {
        result += Integer(entry, "cents") * direction;
      }
    }
    return result;
  }

  QJsonArray Budgets(qint64 book, const QString& month) {
    auto query =
        Run("SELECT category,cents FROM budgets WHERE book_id=? AND month=? ORDER BY category",
            {book, month});
    QJsonArray result;
    while (query.next()) {
      const QString category = query.value(0).toString();
      result.append(QJsonObject{{"category", category},
                                {"cents", query.value(1).toLongLong()},
                                {"used_cents", Used(book, month, category)}});
    }
    return result;
  }

  QJsonObject Statistics(qint64 book, const QString& month) {
    qint64 income = 0, expense = 0, pending = 0;
    QMap<QString, qint64> categories;
    QMap<qint64, QJsonObject> members;
    for (const auto& value : Members(book)) {
      const auto member = value.toObject();
      const qint64 user = Integer(member, "id");
      members[user] = QJsonObject{{"user_id", user},
                                  {"username", member["username"]},
                                  {"paid_cents", 0},
                                  {"share_cents", 0},
                                  {"net_cents", 0}};
    }
    for (const auto& value : Entries(book)) {
      const auto entry = value.toObject();
      if (Text(entry, "date").left(7) != month)
        continue;
      const QString status = Text(entry, "status");
      if (status == "pending")
        ++pending;
      if (status != "approved")
        continue;
      const bool is_expense = Text(entry, "kind") == "expense";
      const qint64 effective = Integer(entry, "cents") * Integer(entry, "direction", 1);
      if (is_expense) {
        expense += effective;
        categories[Text(entry, "category")] += effective;
      } else {
        income += effective;
      }
      const qint64 sign = is_expense ? 1 : -1;
      const qint64 payer = Integer(entry, "payer_id");
      auto payer_row = members[payer];
      payer_row["paid_cents"] = Integer(payer_row, "paid_cents") + effective * sign;
      members[payer] = payer_row;
      for (const auto& share : entry["shares"].toArray()) {
        auto part = share.toObject();
        const qint64 user = Integer(part, "user_id");
        auto row = members[user];
        row["share_cents"] = Integer(row, "share_cents") +
                             Integer(part, "cents") * Integer(entry, "direction", 1) * sign;
        members[user] = row;
      }
    }
    QJsonArray member_rows, category_rows;
    qint64 net_sum = 0;
    for (auto row : members) {
      const qint64 net = Integer(row, "paid_cents") - Integer(row, "share_cents");
      row["net_cents"] = net;
      net_sum += net;
      member_rows.append(row);
    }
    Require(net_sum == 0, "结算数据不守恒，已取消操作");
    for (auto it = categories.cbegin(); it != categories.cend(); ++it) {
      category_rows.append(QJsonObject{{"category", it.key()}, {"cents", it.value()}});
    }
    return {{"income_cents", income},
            {"expense_cents", expense},
            {"balance_cents", income - expense},
            {"pending_count", pending},
            {"categories", category_rows},
            {"members", member_rows}};
  }

  bool IsWrite(const QString& action) const {
    static const QSet<QString> actions = {
        "create_book", "join",   "invite",     "set_role",   "submit", "edit",
        "withdraw",    "review", "void_entry", "set_budget", "settle", "void_settlement"};
    return actions.contains(action);
  }

  void Authorize(const QString& action, const QJsonObject& args) {
    Require(user_ != 0, "请先登录");
    if (action == "books" || action == "create_book" || action == "join" || action == "logout")
      return;
    const qint64 book = Integer(args, "book_id");
    const QString role = Role(book, user_);
    static const QSet<QString> administrators = {"invite",          "set_role",   "review",
                                                 "void_entry",      "set_budget", "settle",
                                                 "void_settlement", "logs",       "export"};
    if (administrators.contains(action))
      Require(role == "admin", "此操作仅允许管理员执行");
    if (action == "submit" || action == "edit" || action == "withdraw") {
      Require(role != "reader", "只读成员不能记账或修改账目");
    }
    if (action == "edit" || action == "withdraw" || action == "review" || action == "void_entry") {
      const auto entry = Entry(book, Integer(args, "id"));
      if (action == "edit" || action == "withdraw") {
        Require(Integer(entry, "creator_id") == user_, "只能操作本人创建的账目");
      }
      if (action == "review")
        Require(Integer(entry, "creator_id") != user_, "管理员不得审核本人账目");
      if (action == "edit" && Integer(entry, "original_id") != 0) {
        Require(role == "admin", "仅管理员可以修改调整记录");
      }
    }
    if (action == "submit" && Integer(args, "original_id") != 0) {
      Require(role == "admin", "仅管理员可以创建调整记录");
    }
    if (action == "settlement_detail" || action == "void_settlement") {
      Require(Scalar("SELECT COUNT(*) FROM settlements WHERE book_id=? AND id=?",
                     {book, Integer(args, "id")}) == 1,
              "结算单不存在或不属于当前账本");
    }
  }

  QJsonObject Authentication(const QString& action, const QJsonObject& args) {
    if (action == "logout") {
      user_ = 0;
      name_.clear();
      return {};
    }
    // A new login attempt ends the previous identity even if validation fails.
    if (action == "login") {
      user_ = 0;
      name_.clear();
    }
    const QString username = Text(args, "username").trimmed();
    const QString password = Text(args, "password");
    Require(!username.isEmpty() && username.size() <= 64, "用户名须为1至64字");
    Require(password.size() >= 6 && password.size() <= 256, "密码须为6至256字");
    if (action == "register") {
      const auto salt = RandomBytes(24);
      const auto hash = DerivePassword(password.toUtf8(), salt, kPasswordIterations);
      Require(Scalar("SELECT COUNT(*) FROM users WHERE username=?", {username}) == 0,
              "用户名已存在");
      auto query =
          Run("INSERT INTO users(username,password_hash,password_salt,iterations) VALUES(?,?,?,?)",
              {username, hash, salt, kPasswordIterations});
      return {{"id", query.lastInsertId().toLongLong()}};
    }
    auto query = Run("SELECT id,password_hash,password_salt,iterations FROM users WHERE username=?",
                     {username});
    Require(query.next(), "用户名或密码错误");
    const auto actual =
        DerivePassword(password.toUtf8(), query.value(2).toByteArray(), query.value(3).toInt());
    Require(ConstantEqual(actual, query.value(1).toByteArray()), "用户名或密码错误");
    user_ = query.value(0).toLongLong();
    name_ = username;
    return {{"id", user_}, {"username", name_}};
  }

  QJsonObject Dispatch(const QString& action, const QJsonObject& args) {
    const qint64 book = Integer(args, "book_id");
    if (action == "books") {
      auto query =
          Run("SELECT b.id,b.name,m.role FROM books b JOIN members m ON m.book_id=b.id WHERE "
              "m.user_id=? ORDER BY b.id",
              {user_});
      QJsonArray result;
      while (query.next())
        result.append(QJsonObject{{"id", query.value(0).toLongLong()},
                                  {"name", query.value(1).toString()},
                                  {"role", query.value(2).toString()}});
      return {{"items", result}};
    }
    if (action == "create_book") {
      const QString name = Text(args, "name").trimmed();
      Require(!name.isEmpty() && name.size() <= 100, "账本名称须为1至100字");
      auto query = Run("INSERT INTO books(name) VALUES(?)", {name});
      const qint64 id = query.lastInsertId().toLongLong();
      Run("INSERT INTO members(book_id,user_id,role) VALUES(?,?,'admin')", {id, user_});
      Log(id, action, id, args);
      return {{"id", id}};
    }
    if (action == "join") {
      auto query = Run("SELECT book_id,expires_at FROM invites WHERE code=?", {Text(args, "code")});
      Require(query.next(), "邀请码无效");
      const qint64 id = query.value(0).toLongLong();
      Require(QDateTime::fromString(query.value(1).toString(), Qt::ISODateWithMs) >
                  QDateTime::currentDateTime(),
              "邀请码已过期");
      Require(
          Scalar("SELECT COUNT(*) FROM members WHERE book_id=? AND user_id=?", {id, user_}) == 0,
          "已经是账本成员");
      Run("INSERT INTO members(book_id,user_id,role) VALUES(?,?,'admin')", {id, user_});
      Log(id, action, user_, args);
      return {{"id", id}};
    }
    if (action == "invite") {
      const QString code = QUuid::createUuid().toString(QUuid::WithoutBraces);
      const QString expires =
          QDateTime::currentDateTime().addSecs(86400).toString(Qt::ISODateWithMs);
      Run("INSERT INTO invites(code,book_id,expires_at) VALUES(?,?,?)", {code, book, expires});
      Log(book, action, book, {{"expires_at", expires}});
      return {{"code", code}, {"expires_at", expires}};
    }
    if (action == "members")
      return {{"items", Members(book)}};
    if (action == "set_role") {
      const qint64 user = Integer(args, "user_id");
      const QString role = Text(args, "role");
      Require(role == "admin" || role == "member" || role == "reader", "角色无效");
      const QString previous = Role(book, user);
      if (previous == "admin" && role != "admin") {
        Require(Scalar("SELECT COUNT(*) FROM members WHERE book_id=? AND role='admin'", {book}) > 1,
                "不能降级最后一位管理员");
      }
      Run("UPDATE members SET role=? WHERE book_id=? AND user_id=?", {role, book, user});
      Log(book, action, user, args);
      return {};
    }
    if (action == "entries") {
      QJsonArray result;
      for (const auto& value : Entries(book)) {
        auto entry = value.toObject();
        bool include = true;
        for (const auto& field : {"status", "kind", "category"}) {
          const QString filter = Text(args, field);
          if (!filter.isEmpty() && Text(entry, field) != filter)
            include = false;
        }
        const QString keyword = Text(args, "keyword");
        if (!keyword.isEmpty() && !QString(Text(entry, "memo") + " " + Text(entry, "category") +
                                           " " + Text(entry, "creator"))
                                       .contains(keyword, Qt::CaseInsensitive))
          include = false;
        const QString date = Text(entry, "date");
        if (!Text(args, "date_from").isEmpty() && date < Text(args, "date_from"))
          include = false;
        if (!Text(args, "date_to").isEmpty() && date > Text(args, "date_to"))
          include = false;
        if (args.contains("min_cents") && Integer(entry, "cents") < Integer(args, "min_cents"))
          include = false;
        if (args.contains("max_cents") && Integer(entry, "cents") > Integer(args, "max_cents"))
          include = false;
        const qint64 member = Integer(args, "member_id");
        if (member != 0) {
          bool involved =
              Integer(entry, "creator_id") == member || Integer(entry, "payer_id") == member;
          for (const auto& part : entry["shares"].toArray())
            involved |= Integer(part.toObject(), "user_id") == member;
          if (!involved)
            include = false;
        }
        if (!include)
          continue;
        entry["corrected"] = HasAdjustment(book, Integer(entry, "id"),
                                            AdjustmentFilter::Approved);
        entry["locked"] = Locked(book, date.left(7));
        result.append(entry);
      }
      return {{"items", result}};
    }
    if (action == "submit" || action == "edit") {
      const qint64 id = Integer(args, "id");
      QJsonObject previous;
      if (action == "edit") {
        previous = Entry(book, id);
        Version(previous, args);
        const QString status = Text(previous, "status");
        Require(status == "pending" || status == "rejected" || status == "withdrawn",
                "只能编辑本人待审、驳回或撤回的账目");
        OpenMonth(book, Text(previous, "date"));
      }
      Quota(book, action == "edit" ? id : 0);
      auto entry = BuildEntry(book, args, previous);
      qint64 result_id = id;
      if (action == "submit") {
        entry["version"] = 1;
        auto query = Run("INSERT INTO entries(book_id,creator_id,body) VALUES(?,?,?)",
                         {book, user_, Json(entry)});
        result_id = query.lastInsertId().toLongLong();
      } else {
        entry["id"] = id;
        Save(book, entry, Integer(previous, "version"));
      }
      Log(book, action, result_id, args);
      QJsonObject result{{"id", result_id}};
      for (const auto& value : Budgets(book, Text(entry, "date").left(7))) {
        const auto budget = value.toObject();
        if (Integer(budget, "used_cents") > Integer(budget, "cents")) {
          result["warning"] = "已超过预算，本笔记录已保存，待审核";
          break;
        }
      }
      return result;
    }
    if (action == "withdraw" || action == "review" || action == "void_entry") {
      const qint64 id = Integer(args, "id");
      auto entry = Entry(book, id);
      Version(entry, args);
      OpenMonth(book, Text(entry, "date"));
      const QString status = Text(entry, "status");
      QString next;
      if (action == "withdraw") {
        Require(status == "pending", "只能撤回待审账目");
        next = "withdrawn";
      } else if (action == "review") {
        Require(status == "pending", "只能审核待审账目");
        Require(args.value("approve").isBool(), "请提供审核结果");
        if (args.value("approve").toBool()) {
          const qint64 original = Integer(entry, "original_id");
          if (original != 0)
            Require(Text(Entry(book, original), "status") == "approved",
                    "原账已失效，不能审核此调整");
          next = "approved";
        } else {
          Require(!Text(args, "reason").trimmed().isEmpty(), "驳回请填写原因");
          next = "rejected";
        }
      } else {
        Require(status == "approved", "只能作废已审核账目");
        Require(!HasAdjustment(book, id, AdjustmentFilter::NonVoid),
                "已关联调整的原账不能整笔作废");
        Require(!Text(args, "reason").trimmed().isEmpty(), "作废请填写原因");
        next = "void";
      }
      entry["status"] = next;
      entry["reason"] = Text(args, "reason");
      if (action == "review")
        entry["reviewer_id"] = user_;
      Save(book, entry, Integer(entry, "version"));
      Log(book, action, id, args);
      return {};
    }
    if (action == "set_budget") {
      const QString month = Month(args);
      OpenMonth(book, month);
      const QString category = Text(args, "category").trimmed();
      Require(category.isEmpty() || EntryCategories().contains(category), "请选择列表中的预算分类");
      const qint64 cents = Integer(args, "cents", -1);
      Require(cents >= 0 && cents <= kMaximumCents, "预算须为0至100万元");
      Run("INSERT INTO budgets(book_id,month,category,cents) VALUES(?,?,?,?) ON "
          "CONFLICT(book_id,month,category) DO UPDATE SET cents=excluded.cents",
          {book, month, category, cents});
      Log(book, action, 0, args);
      return {};
    }
    if (action == "budgets")
      return {{"items", Budgets(book, Month(args))}};
    if (action == "stats")
      return Statistics(book, Month(args));
    if (action == "settlements") {
      auto query =
          Run("SELECT id,month,status,created_at,reason FROM settlements WHERE book_id=? ORDER BY "
              "id DESC",
              {book});
      QJsonArray result;
      while (query.next())
        result.append(QJsonObject{{"id", query.value(0).toLongLong()},
                                  {"month", query.value(1).toString()},
                                  {"status", query.value(2).toString()},
                                  {"created_at", query.value(3).toString()},
                                  {"reason", query.value(4).toString()}});
      return {{"items", result}};
    }
    if (action == "settlement_detail") {
      auto query = Run("SELECT month,status,snapshot FROM settlements WHERE book_id=? AND id=?",
                       {book, Integer(args, "id")});
      Require(query.next(), "结算单不存在");
      return {{"items", Object(query.value(2).toString())["members"]},
              {"month", query.value(0).toString()},
              {"status", query.value(1).toString()}};
    }
    if (action == "settle") {
      const QString month = Month(args);
      Require(month <= QDate::currentDate().toString("yyyy-MM"), "不能结算未来月份");
      Require(
          Scalar("SELECT COUNT(*) FROM settlements WHERE book_id=? AND month=? AND status='active'",
                 {book, month}) == 0,
          "该月已有有效结算单");
      auto statistics = Statistics(book, month);
      Require(Integer(statistics, "pending_count") == 0, "此月份仍有待审账目，请先完成审核");
      bool has_effective_entry = false;
      for (const auto& value : Entries(book)) {
        const auto entry = value.toObject();
        if (Text(entry, "date").left(7) == month && Text(entry, "status") == "approved") {
          has_effective_entry = true;
          break;
        }
      }
      Require(has_effective_entry, "此月份没有有效账目，不能生成空结算单");
      auto query =
          Run("INSERT INTO settlements(book_id,month,status,created_at,snapshot) "
              "VALUES(?,?,'active',?,?)",
              {book, month, Timestamp(), Json(statistics)});
      const qint64 id = query.lastInsertId().toLongLong();
      if (failure_point_ == "after_snapshot")
        throw DomainError("测试注入：快照写入后失败");
      Run("INSERT OR IGNORE INTO month_locks(book_id,month) VALUES(?,?)", {book, month});
      Log(book, action, id, args);
      return {{"id", id}};
    }
    if (action == "void_settlement") {
      const qint64 id = Integer(args, "id");
      const QString reason = Text(args, "reason").trimmed();
      Require(!reason.isEmpty() && reason.size() <= 4000, "请填写最多4000字的作废原因");
      auto query =
          Run("UPDATE settlements SET status='void',reason=? WHERE book_id=? AND id=? AND "
              "status='active'",
              {reason, book, id});
      Require(query.numRowsAffected() == 1, "结算单已经作废");
      // month_locks deliberately outlive every settlement version.
      Log(book, action, id, args);
      return {};
    }
    if (action == "logs") {
      auto query =
          Run("SELECT l.created_at,u.username,l.action,l.object_id,l.detail FROM logs l JOIN users "
              "u ON u.id=l.actor_id WHERE l.book_id=? ORDER BY l.id DESC",
              {book});
      QJsonArray result;
      while (query.next())
        result.append(QJsonObject{{"created_at", query.value(0).toString()},
                                  {"actor", query.value(1).toString()},
                                  {"action", query.value(2).toString()},
                                  {"object_id", query.value(3).toLongLong()},
                                  {"detail", query.value(4).toString()}});
      return {{"items", result}};
    }
    if (action == "export") {
      const QString type = Text(args, "type");
      QString csv = QChar(0xfeff);
      if (type == "logs") {
        csv += "时间,操作人,动作,对象编号,详情\r\n";
        for (const auto& value : Dispatch("logs", args)["items"].toArray()) {
          const auto row = value.toObject();
          QStringList cells;
          for (const auto& key : {"created_at", "actor", "action"})
            cells.append(CsvCell(Text(row, key)));
          cells.append(QString::number(Integer(row, "object_id")));
          cells.append(CsvCell(Text(row, "detail")));
          csv += cells.join(',') + "\r\n";
        }
      } else {
        Require(type == "stats", "导出类型应为stats或logs");
        const auto statistics = Statistics(book, Month(args));
        csv += "月份,收入(分),支出(分),结余(分)\r\n" + CsvCell(Month(args)) + "," +
               QString::number(Integer(statistics, "income_cents")) + "," +
               QString::number(Integer(statistics, "expense_cents")) + "," +
               QString::number(Integer(statistics, "balance_cents")) +
               "\r\n\r\n成员,实付净额(分),承担净额(分),应收净额(分)\r\n";
        for (const auto& value : statistics["members"].toArray()) {
          const auto row = value.toObject();
          csv += CsvCell(Text(row, "username")) + "," +
                 QString::number(Integer(row, "paid_cents")) + "," +
                 QString::number(Integer(row, "share_cents")) + "," +
                 QString::number(Integer(row, "net_cents")) + "\r\n";
        }
      }
      return {{"csv", csv}};
    }
    throw DomainError("未知业务动作：" + action);
  }

  QJsonObject Execute(const QString& action, const QJsonObject& args) {
    if (action == "login" || action == "register" || action == "logout")
      return Authentication(action, args);
    // A single writer lock serializes quota, version, role, and idempotency checks.
    // Readers also use a transaction so each aggregate sees one consistent view.
    Run(IsWrite(action) ? "BEGIN IMMEDIATE" : "BEGIN");
    try {
      Authorize(action, args);
      QString digest;
      QString request;
      if (IsWrite(action)) {
        request = Text(args, "request_id");
        Require(!request.isEmpty() && request.size() <= 128 && !QUuid(request).isNull(),
                "写入必须带非空UUID请求号");
        digest = QString::fromLatin1(
            QCryptographicHash::hash(action.toUtf8() + '\n' + Json(args).toUtf8(),
                                     QCryptographicHash::Sha256)
                .toHex());
        auto query = Run("SELECT digest,response FROM requests WHERE user_id=? AND request_id=?",
                         {user_, request});
        if (query.next()) {
          Require(query.value(0).toString() == digest, "同一请求号不能用于不同内容");
          const auto result = Object(query.value(1).toString());
          Run("COMMIT");
          return result;
        }
      }
      const auto result = Dispatch(action, args);
      if (IsWrite(action)) {
        Run("INSERT INTO requests(user_id,request_id,digest,response) VALUES(?,?,?,?)",
            {user_, request, digest, Json(result)});
      }
      if (action == "settle" && failure_point_ == "before_commit")
        throw DomainError("测试注入：提交前失败");
      Run("COMMIT");
      return result;
    } catch (...) {
      database_.rollback();
      throw;
    }
  }

  QSqlDatabase database_;
  QString connection_;
  qint64 user_ = 0;
  QString name_;
  QString failure_point_;
};

LedgerService::LedgerService(const QString& database_path) : impl_(new Impl(database_path)) {}
LedgerService::~LedgerService() = default;
QJsonObject LedgerService::execute(const QString& action, const QJsonObject& args) {
  return impl_->Execute(action, args);
}
qint64 LedgerService::userId() const { return impl_->user_; }
QString LedgerService::userName() const { return impl_->name_; }
void LedgerService::setFailurePoint(const QString& point) { impl_->failure_point_ = point; }
}  // namespace hajimi
