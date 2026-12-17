#include <QDate>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <functional>
#include <numeric>

#include "ledger_service.h"
#include "money.h"

using hajimi::DomainError;
using hajimi::FormatMoney;
using hajimi::LedgerService;
using hajimi::ParseMoney;
using hajimi::SplitEqually;
namespace {
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
qint64 idOf(const QJsonObject& o) { return o.value("id").toInteger(); }
QString month() { return QDate::currentDate().toString("yyyy-MM"); }
QJsonObject writing(QJsonObject o = {}) {
  o["request_id"] = uuid();
  return o;
}
bool denied(const std::function<void()>& fn) {
  try {
    fn();
  } catch (const DomainError&) {
    return true;
  }
  return false;
}
struct Fixture {
  QTemporaryDir dir;
  QString path;
  LedgerService a, b, c, outsider;
  qint64 alice = 0, bob = 0, carol = 0, book = 0;
  explicit Fixture(const QString& databasePath = {})
      : path(databasePath.isEmpty() ? dir.filePath("ledger.sqlite") : databasePath),
        a(path),
        b(path),
        c(path),
        outsider(path) {
    alice = account(a, "alice");
    bob = account(b, "bob");
    carol = account(c, "carol");
    account(outsider, "outsider");
    book = idOf(a.execute("create_book", writing({{"name", "旅行账本"}})));
    auto code = a.execute("invite", write()).value("code").toString();
    b.execute("join", writing({{"code", code}}));
    c.execute("join", writing({{"code", code}}));
  }
  static qint64 account(LedgerService& s, const QString& name) {
    auto args = QJsonObject{{"username", name}, {"password", "Secret-test-password-928!"}};
    qint64 id = idOf(s.execute("register", args));
    s.execute("login", args);
    return id;
  }
  QJsonObject base() const { return {{"book_id", book}}; }
  QJsonObject write() const { return writing(base()); }
  QJsonObject entryArgs(qint64 cents = 101,
                        const QString& date = QDate::currentDate().toString(Qt::ISODate)) const {
    return writing(
        {{"book_id", book},
         {"kind", "expense"},
         {"cents", cents},
         {"category", "餐饮"},
         {"date", date},
         {"memo", "测试午餐"},
         {"payer_id", alice},
         {"split", "equal"},
         {"shares", QJsonArray{QJsonObject{{"user_id", alice}}, QJsonObject{{"user_id", bob}},
                               QJsonObject{{"user_id", carol}}}}});
  }
  qint64 submit(qint64 cents = 101,
                const QString& date = QDate::currentDate().toString(Qt::ISODate)) {
    return idOf(a.execute("submit", entryArgs(cents, date)));
  }
  QJsonArray entries(LedgerService* s = nullptr) {
    return (s ? s : &a)->execute("entries", base())["items"].toArray();
  }
  QJsonObject entry(qint64 id) {
    for (auto e : entries())
      if (idOf(e.toObject()) == id)
        return e.toObject();
    throw DomainError("测试未找到账目");
  }
  QJsonObject change(qint64 id) {
    auto r = write();
    r["id"] = id;
    r["version"] = entry(id)["version"];
    return r;
  }
  void approve(qint64 id) {
    auto r = change(id);
    r["approve"] = true;
    b.execute("review", r);
  }
  void role(qint64 user, const QString& role) {
    auto r = write();
    r["user_id"] = user;
    r["role"] = role;
    a.execute("set_role", r);
  }
  QJsonObject stats(const QString& m = month()) {
    auto r = base();
    r["month"] = m;
    return a.execute("stats", r);
  }
  qint64 settle(const QString& m = month()) {
    auto r = write();
    r["month"] = m;
    return idOf(a.execute("settle", r));
  }
};
}  // namespace

class LedgerTests : public QObject {
  Q_OBJECT
  void check(const std::function<void()>& fn) {
    try {
      fn();
    } catch (const std::exception& e) {
      QFAIL(e.what());
    }
  }
 private slots:

  void strictDecimal_data() {
    QTest::addColumn<QString>("input");
    QTest::addColumn<bool>("allowZero");
    QTest::addColumn<qint64>("expected");
    auto row = [](const char* name, QString amount, qint64 result, bool zero = false) {
      QTest::newRow(name) << amount << zero << result;
    };
    row("integer", "100", 10000);
    row("penny", "0.01", 1);
    row("tenth", "2.3", 230);
    row("twoPlaces", "12.34", 1234);
    row("leadingZeros", "0001.02", 102);
    row("maximum", "1000000.00", 100000000);
    row("overByPenny", "1000000.01", -1);
    row("overByYuan", "1000001", -1);
    row("overflow", "999999999999999999999999", -1);
    row("zero", "0", -1);
    row("zeroAllowed", "0.00", 0, true);
    row("negative", "-1", -1);
    row("plus", "+1", -1);
    row("empty", "", -1);
    row("text", "abc", -1);
    row("exponent", "1e2", -1);
    row("thirdPlace", "1.001", -1);
    row("missingWhole", ".2", -1);
    row("trailingDot", "2.", -1);
    row("space", " 1", -1);
    row("fullWidth", "１２", -1);
    row("trailingLF", "1\n", -1);
    row("fractionLF", "1.2\n", -1);
    row("embeddedNul", QString::fromLatin1("1\0", 2), -1);
  }

  void strictDecimal() {
    QFETCH(QString, input);
    QFETCH(bool, allowZero);
    QFETCH(qint64, expected);
    qint64 actual = -1;
    try {
      actual = ParseMoney(input, allowZero);
    } catch (const DomainError&) {
      QVERIFY(expected == -1);
    }
    QCOMPARE(actual, expected);
  }

  void failedOpenReleasesConnection() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile blocker(dir.filePath("file"));
    QVERIFY(blocker.open(QIODevice::WriteOnly));
    blocker.close();
    const auto before = QSqlDatabase::connectionNames().size();
    QVERIFY(denied([&] { LedgerService unavailable(blocker.fileName() + "/bad.sqlite"); }));
    QCOMPARE(QSqlDatabase::connectionNames().size(), before);
  }

  void budgetWarningsCoverWholeMonth() {
    check([&] {
      Fixture f;
      auto limit = f.write();
      limit["month"] = month();
      limit["category"] = "餐饮";
      limit["cents"] = 100;
      f.a.execute("set_budget", limit);
      auto first = f.a.execute("submit", f.entryArgs(101));
      QVERIFY(first.contains("warning"));
      auto income = f.entryArgs(200);
      income["kind"] = "income";
      const auto in = f.a.execute("submit", income);
      auto housing = f.entryArgs(500);
      housing["category"] = "居住";
      const auto other = f.a.execute("submit", housing);
      qInfo() << "income warning:" << in.contains("warning")
              << "unrelated category warning:" << other.contains("warning");
      QVERIFY(in.contains("warning"));
      QVERIFY(other.contains("warning"));
      f.approve(idOf(first));
      auto refund = f.entryArgs(10);
      refund["direction"] = -1;
      refund["original_id"] = idOf(first);
      QVERIFY(f.a.execute("submit", refund).contains("warning"));
      limit["request_id"] = uuid();
      limit["category"] = "";
      f.a.execute("set_budget", limit);
      housing["request_id"] = uuid();
      QVERIFY(f.a.execute("submit", housing).contains("warning"));
    });
  }

  void onlyApprovedAdjustmentsMarkCorrected() {
    check([&] {
      Fixture f;
      auto original = f.submit(1000);
      f.approve(original);
      auto adjustment = f.entryArgs(10);
      adjustment["original_id"] = original;
      adjustment["direction"] = -1;
      auto id = idOf(f.a.execute("submit", adjustment));
      auto corrected = [&] { return f.entry(original)["corrected"].toBool(); };
      auto remove = f.change(original);
      remove["reason"] = "check linked original";
      QVERIFY(denied([&] { f.a.execute("void_entry", remove); }));
      QCOMPARE(f.stats()["expense_cents"].toInteger(), 1000);
      QCOMPARE(corrected(), false);
      f.a.execute("withdraw", f.change(id));
      QVERIFY(!corrected());
      adjustment["request_id"] = uuid();
      id = idOf(f.a.execute("submit", adjustment));
      auto reject = f.change(id);
      reject["approve"] = false;
      reject["reason"] = "not confirmed";
      f.b.execute("review", reject);
      QVERIFY(!corrected());
      adjustment["request_id"] = uuid();
      id = idOf(f.a.execute("submit", adjustment));
      f.approve(id);
      QVERIFY(corrected());
      QCOMPARE(f.stats()["expense_cents"].toInteger(), 990);
      auto cancel = f.change(id);
      cancel["reason"] = "cancel adjustment";
      f.a.execute("void_entry", cancel);
      QVERIFY(!corrected());
      QCOMPARE(f.stats()["expense_cents"].toInteger(), 1000);
    });
  }

  void sharedLedgerJourney() {
    check([&] {
      Fixture f;
      QCOMPARE(f.a.userId(), f.alice);
      QCOMPARE(f.b.execute("members", f.base())["items"].toArray().size(), 3);
      auto query = f.base();
      query["month"] = month();
      auto limit = writing(query);
      limit["category"] = "餐饮";
      limit["cents"] = ParseMoney("100");
      f.a.execute("set_budget", limit);
      auto used = [&]() {
        return f.b.execute("budgets", query)["items"].toArray().first()
            .toObject()["used_cents"].toInteger();
      };
      const auto id = f.submit(ParseMoney("120.00"));
      QCOMPARE(used(), 12000);
      QCOMPARE(f.stats()["pending_count"].toInteger(), 1);
      QCOMPARE(f.stats()["expense_cents"].toInteger(), 0);
      QVERIFY(denied([&] { f.settle(); }));
      qInfo() << "members=3 budget=10000 pendingUsed=12000 expense=0 settlement=blocked";
      f.approve(id);
      QCOMPARE(used(), 12000);
      QCOMPARE(f.stats()["expense_cents"].toInteger(), 12000);
      const auto bill = f.settle();
      auto detail = f.base();
      detail["id"] = bill;
      const auto rows = f.c.execute("settlement_detail", detail)["items"].toArray();
      QCOMPARE(rows.size(), 3);
      qint64 sum = 0;
      for (const auto& value : rows) {
        const auto person = value.toObject();
        const auto net = person["net_cents"].toInteger();
        QCOMPARE(net, person["user_id"].toInteger() == f.alice ? 8000 : -4000);
        sum += net;
      }
      QCOMPARE(sum, 0);
      const auto logs = f.b.execute("logs", f.base())["items"].toArray();
      QVERIFY(!logs.isEmpty());
      QCOMPARE(logs.first().toObject()["action"].toString(), QString("settle"));
      qInfo() << "approvedUsed=12000 expense=12000 net=[8000,-4000,-4000] log=settle";
    });
  }
  void fixedCategoriesRestrictNewBudgetsAndEntries() {
    check([&] {
      Fixture f;
      auto budget = f.write();
      budget["month"] = month();
      budget["category"] = "";
      budget["cents"] = 50000;
      f.a.execute("set_budget", budget);
      for (const QString& invalid : {"111", "吃饭", "餐飲", "餐饮111"}) {
        auto args = f.entryArgs();
        args["category"] = invalid;
        QVERIFY2(denied([&] { f.a.execute("submit", args); }), qPrintable(invalid));
        auto rejected_budget = f.write();
        rejected_budget["month"] = month();
        rejected_budget["category"] = invalid;
        rejected_budget["cents"] = 10000;
        QVERIFY2(denied([&] { f.a.execute("set_budget", rejected_budget); }), qPrintable(invalid));
      }
      QCOMPARE(f.entries().size(), 0);
      for (const QString& category : {"餐饮", "生活", "居住", "交通", "公共补贴", "其他"}) {
        auto args = f.entryArgs();
        args["category"] = category;
        const auto id = idOf(f.a.execute("submit", args));
        f.approve(id);
        auto allowed_budget = f.write();
        allowed_budget["month"] = month();
        allowed_budget["category"] = category;
        allowed_budget["cents"] = 10000;
        f.a.execute("set_budget", allowed_budget);
        QCOMPARE(f.entry(id)["category"].toString(), category);
      }
      auto query = f.base();
      query["month"] = month();
      const auto budgets = f.a.execute("budgets", query)["items"].toArray();
      QCOMPARE(budgets.size(), 7);
      for (const auto& value : budgets) {
        const auto row = value.toObject();
        QCOMPARE(row["used_cents"].toInteger(),
                 row["category"].toString().isEmpty() ? qint64(606) : qint64(101));
      }
      auto invalid_edit = f.entryArgs();
      const auto pending = idOf(f.a.execute("submit", invalid_edit));
      invalid_edit = f.entryArgs();
      invalid_edit["id"] = pending;
      invalid_edit["version"] = f.entry(pending)["version"];
      invalid_edit["category"] = "111";
      QVERIFY(denied([&] { f.a.execute("edit", invalid_edit); }));
    });
  }
  void legacyCategoriesKeepHistoryAndAllowCorrections() {
    check([&] {
      Fixture f;
      const auto original = f.submit();
      f.approve(original);
      const auto pending = f.submit();
      const auto connection = uuid();
      {
        auto database = QSqlDatabase::addDatabase("QSQLITE", connection);
        database.setDatabaseName(f.path);
        QVERIFY(database.open());
        {
          QSqlQuery query(database);
          for (const auto id : {original, pending}) {
            auto body = f.entry(id);
            body["category"] = "111";
            query.prepare("UPDATE entries SET body=? WHERE id=?");
            query.addBindValue(QString::fromUtf8(QJsonDocument(body).toJson()));
            query.addBindValue(id);
            QVERIFY(query.exec());
          }
          query.prepare("INSERT INTO budgets(book_id,month,category,cents) VALUES(?,?,'111',?)");
          query.addBindValue(f.book);
          query.addBindValue(month());
          query.addBindValue(10000);
          QVERIFY(query.exec());
        }
        database.close();
      }
      QSqlDatabase::removeDatabase(connection);
      QCOMPARE(f.entry(original)["category"].toString(), QString("111"));
      auto args = f.entryArgs();
      args["id"] = pending;
      args["version"] = f.entry(pending)["version"];
      args["category"] = "111";
      f.a.execute("edit", args);
      QCOMPARE(f.entry(pending)["category"].toString(), QString("111"));
      auto adjustment = f.entryArgs(20);
      adjustment["original_id"] = original;
      adjustment["direction"] = -1;
      const auto adjusted = idOf(f.a.execute("submit", adjustment));
      QCOMPARE(f.entry(adjusted)["category"].toString(), QString("111"));
      auto query = f.base();
      query["month"] = month();
      const auto budgets = f.a.execute("budgets", query)["items"].toArray();
      QCOMPARE(budgets.size(), 1);
      QCOMPARE(budgets[0].toObject()["category"].toString(), QString("111"));
      QCOMPARE(budgets[0].toObject()["used_cents"].toInteger(), qint64(202));
    });
  }
  void moneyRejectsInvalidAndEnforcesLimit() {
    check([&] {
      QCOMPARE(ParseMoney("1000000.00"), qint64(100000000));
      QCOMPARE(ParseMoney("0.01"), qint64(1));
      QCOMPARE(ParseMoney("0", true), qint64(0));
      QCOMPARE(FormatMoney(123), QString("1.23"));
      for (const QString& value :
           {"", "0", "-1", "1.001", "nan", "1e2", "1000000.01", "99999999999999999999999", "1,00"})
        QVERIFY2(denied([&] { ParseMoney(value); }), qPrintable(value));
    });
  }
  void equalSplitConservesRemainderWithoutReplacement() {
    check([&] {
      for (qint64 cents : {qint64(1), qint64(2), qint64(100), qint64(100000000)}) {
        for (int count : {1, 3, 7}) {
          const auto parts = SplitEqually(cents, count);
          QCOMPARE(parts.size(), count);
          QCOMPARE(std::accumulate(parts.begin(), parts.end(), qint64(0)), cents);
          int extra = 0;
          for (auto p : parts) {
            QVERIFY(p == cents / count || p == cents / count + 1);
            extra += p > cents / count;
          }
          QCOMPARE(extra, static_cast<int>(cents % count));
        }
      }
      QVERIFY(denied([&] { SplitEqually(1, 0); }));
      QVERIFY(denied([&] { SplitEqually(-1, 3); }));
    });
  }
  void authenticationRejectsWrongPasswordAndSqlInjection() {
    check([&] {
      QTemporaryDir dir;
      QString path = dir.filePath("auth.sqlite");
      {
        LedgerService s(path);
        QVERIFY(denied([&] { s.execute("books"); }));
        Fixture::account(s, "alice");
        s.execute("logout");
        QCOMPARE(s.userId(), qint64(0));
        QVERIFY(denied([&] {
          s.execute("login", {{"username", "alice"}, {"password", "incorrect"}});
        }));
        QCOMPARE(s.userId(), qint64(0));
        QVERIFY(denied([&] {
          s.execute("login", {{"username", "alice' OR 1=1 --"}, {"password", "incorrect"}});
        }));
        QVERIFY(denied([&] {
          s.execute("register", {{"username", "alice"}, {"password", "another-password"}});
        }));
        s.execute("login", {{"username", "alice"}, {"password", "Secret-test-password-928!"}});
        QVERIFY(s.userId() > 0);
      }
      QFile file(path);
      QVERIFY(file.open(QIODevice::ReadOnly));
      QVERIFY(!file.readAll().contains("Secret-test-password-928!"));
    });
  }
  void createAndJoinGiveAdministrator() {
    check([&] {
      Fixture f;
      for (auto* s : {&f.a, &f.b, &f.c}) {
        const auto books = s->execute("books")["items"].toArray();
        QCOMPARE(books.size(), 1);
        QCOMPARE(books.first().toObject()["role"].toString(), QString("admin"));
      }
      QVERIFY(f.a.execute("members", f.base())["items"].toArray().size() == 3);
      QVERIFY(denied([&] { f.outsider.execute("join", writing({{"code", "unknown"}})); }));
    });
  }
  void failedLoginAlwaysClearsPreviousIdentity() {
    check([&] {
      QTemporaryDir dir;
      LedgerService s(dir.filePath("session.sqlite"));
      Fixture::account(s, "alice");
      QVERIFY(s.userId() > 0);
      QVERIFY(denied([&] { s.execute("login", {{"username", "alice"}, {"password", "bad"}}); }));
      QCOMPARE(s.userId(), qint64(0));
      QVERIFY(s.userName().isEmpty());
      QVERIFY(denied([&] { s.execute("books"); }));
    });
  }
  void writeRequestsRequireUuid() {
    check([&] {
      Fixture f;
      auto request = f.entryArgs();
      request["request_id"] = "not-a-uuid";
      QVERIFY(denied([&] { f.a.execute("submit", request); }));
      request.remove("request_id");
      QVERIFY(denied([&] { f.a.execute("submit", request); }));
      QCOMPARE(f.entries().size(), 0);
    });
  }
  void rolesAndOutsidersAreEnforcedByService() {
    check([&] {
      Fixture f;
      f.role(f.bob, "member");
      f.role(f.carol, "reader");
      auto request = f.entryArgs();
      request["payer_id"] = f.bob;
      request["shares"] =
          QJsonArray{QJsonObject{{"user_id", f.alice}}, QJsonObject{{"user_id", f.bob}}};
      QVERIFY(idOf(f.b.execute("submit", request)) > 0);
      QVERIFY(denied([&] { f.c.execute("submit", request); }));
      QVERIFY(denied([&] { f.outsider.execute("entries", f.base()); }));
      QVERIFY(denied([&] {
        f.outsider.execute("stats", {{"book_id", f.book}, {"month", month()}});
      }));
      QVERIFY(denied([&] {
        f.b.execute("set_role",
                    writing({{"book_id", f.book}, {"user_id", f.carol}, {"role", "admin"}}));
      }));
      QVERIFY(denied([&] { f.role(f.alice, "member"); }));
      QVERIFY(!f.c.execute("entries", f.base())["items"].toArray().isEmpty());
      auto readerSplit = f.entryArgs();
      QVERIFY(denied([&] { f.a.execute("submit", readerSplit); }));
    });
  }
  void administratorCannotReviewOwnEntry() {
    check([&] {
      Fixture f;
      auto id = f.submit();
      auto r = f.change(id);
      r["approve"] = true;
      QVERIFY(denied([&] { f.a.execute("review", r); }));
      QCOMPARE(f.entry(id)["status"].toString(), QString("pending"));
      f.approve(id);
      QCOMPARE(f.entry(id)["status"].toString(), QString("approved"));
    });
  }
  void serviceValidatesCentsAndManualShareSum() {
    check([&] {
      Fixture f;
      for (qint64 cents : {qint64(0), qint64(-1), qint64(100000001)}) {
        QVERIFY(denied([&] { f.a.execute("submit", f.entryArgs(cents)); }));
      }
      auto invalid = f.entryArgs();
      invalid["cents"] = 1.5;
      QVERIFY(denied([&] { f.a.execute("submit", invalid); }));
      invalid = f.entryArgs(100);
      invalid["split"] = "manual";
      invalid["shares"] = QJsonArray{QJsonObject{{"user_id", f.alice}, {"cents", 60}},
                                     QJsonObject{{"user_id", f.bob}, {"cents", 30}}};
      QVERIFY(denied([&] { f.a.execute("submit", invalid); }));
      invalid["request_id"] = uuid();
      invalid["shares"] = QJsonArray{QJsonObject{{"user_id", f.alice}, {"cents", 60}},
                                     QJsonObject{{"user_id", f.bob}, {"cents", 40}}};
      auto id = idOf(f.a.execute("submit", invalid));
      auto shares = f.entry(id)["shares"].toArray();
      QCOMPARE(shares.size(), 2);
      qint64 sum = 0;
      for (auto s : shares)
        sum += s.toObject()["cents"].toInteger();
      QCOMPARE(sum, qint64(100));
      QVERIFY(f.submit(100000000) > 0);
    });
  }
  void replayChecksCurrentAuthorizationBeforeCachedSuccess() {
    check([&] {
      Fixture f;
      auto request = f.entryArgs();
      auto id = idOf(f.b.execute("submit", request));
      QVERIFY(id > 0);
      f.role(f.bob, "reader");
      QVERIFY(denied([&] { f.b.execute("submit", request); }));
      QCOMPARE(f.entries().size(), 1);
    });
  }
  void pendingQuotaAndIdempotentReplay() {
    check([&] {
      Fixture f;
      auto request = f.entryArgs();
      auto first = f.a.execute("submit", request);
      QCOMPARE(f.a.execute("submit", request), first);
      for (int i = 0; i < 4; ++i)
        f.submit();
      QCOMPARE(f.entries().size(), 5);
      QCOMPARE(f.a.execute("submit", request), first);
      QVERIFY(denied([&] { f.submit(); }));
      auto changed = request;
      changed["memo"] = "同号篡改";
      QVERIFY(denied([&] { f.a.execute("submit", changed); }));
      auto r = f.change(idOf(first));
      f.a.execute("withdraw", r);
      QVERIFY(f.submit() > 0);
    });
  }
  void staleVersionAndOtherAuthorsCannotMutate() {
    check([&] {
      Fixture f;
      auto id = f.submit();
      auto stale = f.change(id);
      auto edit = f.entryArgs(202);
      edit["id"] = id;
      edit["version"] = stale["version"];
      f.a.execute("edit", edit);
      QVERIFY(denied([&] { f.a.execute("withdraw", stale); }));
      auto fresh = f.change(id);
      QVERIFY(denied([&] { f.b.execute("withdraw", fresh); }));
      QCOMPARE(f.entry(id)["cents"].toInteger(), qint64(202));
      QVERIFY(f.entry(id)["version"].toInteger() > stale["version"].toInteger());
    });
  }
  void budgetIncludesPendingAndAllowsOverrun() {
    check([&] {
      Fixture f;
      auto r = f.write();
      r["month"] = month();
      r["category"] = "";
      r["cents"] = 100;
      f.a.execute("set_budget", r);
      auto result = f.a.execute("submit", f.entryArgs(101));
      QVERIFY(idOf(result) > 0);
      QVERIFY(!result.value("warning").toString().isEmpty());
      auto query = f.base();
      query["month"] = month();
      auto rows = f.a.execute("budgets", query)["items"].toArray();
      QCOMPARE(rows.size(), 1);
      QCOMPARE(rows.first().toObject()["used_cents"].toInteger(), qint64(101));
      f.approve(idOf(result));
      QCOMPARE(f.a.execute("budgets", query)["items"]
                   .toArray()
                   .first()
                   .toObject()["used_cents"]
                   .toInteger(),
               qint64(101));
    });
  }
  void withdrawEditAndRejectedResubmission() {
    check([&] {
      Fixture f;
      auto id = f.submit();
      f.a.execute("withdraw", f.change(id));
      QCOMPARE(f.entry(id)["status"].toString(), QString("withdrawn"));
      auto edit = f.entryArgs(234);
      edit["id"] = id;
      edit["version"] = f.entry(id)["version"];
      f.a.execute("edit", edit);
      QCOMPARE(f.entry(id)["status"].toString(), QString("pending"));
      auto review = f.change(id);
      review["approve"] = false;
      review["reason"] = "金额有误";
      f.b.execute("review", review);
      QCOMPARE(f.entry(id)["status"].toString(), QString("rejected"));
      edit = f.entryArgs(345);
      edit["id"] = id;
      edit["version"] = f.entry(id)["version"];
      f.a.execute("edit", edit);
      QCOMPARE(f.entry(id)["status"].toString(), QString("pending"));
      f.approve(id);
      edit["request_id"] = uuid();
      edit["version"] = f.entry(id)["version"];
      QVERIFY(denied([&] { f.a.execute("edit", edit); }));
    });
  }
  void adjustmentsPreserveOriginalAndBelongToCurrentMonth() {
    check([&] {
      Fixture f;
      auto previous = QDate::currentDate().addMonths(-1).toString(Qt::ISODate);
      auto original = f.submit(1000, previous);
      f.approve(original);
      for (int direction : {1, -1}) {
        auto adjustment = f.entryArgs(100, previous);
        adjustment["original_id"] = original;
        adjustment["direction"] = direction;
        auto id = idOf(f.a.execute("submit", adjustment));
        QCOMPARE(f.entry(id)["date"].toString().left(7), month());
        f.approve(id);
      }
      QCOMPARE(f.entry(original)["cents"].toInteger(), qint64(1000));
      QVERIFY(f.entry(original)["corrected"].toBool());
      auto r = f.change(original);
      r["reason"] = "试图删除调整链";
      QVERIFY(denied([&] { f.a.execute("void_entry", r); }));
      QCOMPARE(f.stats()["expense_cents"].toInteger(), qint64(0));
      QCOMPARE(f.stats(previous.left(7))["expense_cents"].toInteger(), qint64(1000));
    });
  }
  void pendingReversalDoesNotReleaseBudget() {
    check([&] {
      Fixture f;
      auto original = f.submit(1000);
      f.approve(original);
      auto r = f.write();
      r["month"] = month();
      r["category"] = "";
      r["cents"] = 1000;
      f.a.execute("set_budget", r);
      auto adjustment = f.entryArgs(100);
      adjustment["original_id"] = original;
      adjustment["direction"] = -1;
      f.a.execute("submit", adjustment);
      auto q = f.base();
      q["month"] = month();
      QCOMPARE(
          f.a.execute("budgets", q)["items"].toArray().first().toObject()["used_cents"].toInteger(),
          qint64(1000));
    });
  }
  void historicalPayerRoleChangeDoesNotBreakAdjustments() {
    check([&] {
      Fixture f;
      auto original = f.submit(1000);
      f.approve(original);
      f.role(f.alice, "reader");
      auto request = f.entryArgs(100);
      request["original_id"] = original;
      request["shares"] =
          QJsonArray{QJsonObject{{"user_id", f.bob}}, QJsonObject{{"user_id", f.carol}}};
      auto adjustment = idOf(f.b.execute("submit", request));
      QCOMPARE(f.entry(adjustment)["payer_id"].toInteger(), f.alice);
      auto review = f.change(adjustment);
      review["approve"] = true;
      f.c.execute("review", review);
      auto ordinary = request;
      ordinary.remove("original_id");
      ordinary["request_id"] = uuid();
      QVERIFY(denied([&] { f.b.execute("submit", ordinary); }));
    });
  }
  void pendingEntriesBlockOnlyTheirOwnMonthSettlement() {
    check([&] {
      Fixture f;
      auto id = f.submit();
      QVERIFY(denied([&] { f.settle(); }));
      f.approve(id);
      f.submit(90, QDate::currentDate().addMonths(-1).toString(Qt::ISODate));
      QVERIFY(f.settle() > 0);
    });
  }
  void emptyMonthCannotCreateSettlement() {
    check([&] {
      Fixture f;
      QVERIFY(denied([&] { f.settle(); }));
      QCOMPARE(f.a.execute("settlements", f.base())["items"].toArray().size(), 0);
      auto id = f.submit();
      f.a.execute("withdraw", f.change(id));
      QVERIFY(denied([&] { f.settle(); }));
      auto r = f.entryArgs();
      r["id"] = id;
      r["version"] = f.entry(id)["version"];
      f.a.execute("edit", r);
      f.approve(id);
      QVERIFY(f.settle() > 0);
    });
  }
  void settlementNetIsConservedForIncomeAndExpense() {
    check([&] {
      Fixture f;
      auto expense = f.submit(101);
      f.approve(expense);
      auto income = f.entryArgs(40);
      income["kind"] = "income";
      income["payer_id"] = f.bob;
      auto id = idOf(f.a.execute("submit", income));
      f.approve(id);
      QCOMPARE(f.stats()["expense_cents"].toInteger(), qint64(101));
      QCOMPARE(f.stats()["income_cents"].toInteger(), qint64(40));
      auto sid = f.settle();
      auto q = f.base();
      q["id"] = sid;
      auto rows = f.a.execute("settlement_detail", q)["items"].toArray();
      QCOMPARE(rows.size(), 3);
      qint64 total = 0, paid = 0, share = 0;
      for (auto value : rows) {
        auto r = value.toObject();
        total += r["net_cents"].toInteger();
        paid += r["paid_cents"].toInteger();
        share += r["share_cents"].toInteger();
        QCOMPARE(r["net_cents"].toInteger(),
                 r["paid_cents"].toInteger() - r["share_cents"].toInteger());
      }
      QCOMPARE(total, qint64(0));
      QCOMPARE(paid, qint64(61));
      QCOMPARE(share, qint64(61));
    });
  }
  void injectedSettlementFailureRollsBackAllWrites() {
    check([&] {
      Fixture f;
      auto id = f.submit();
      f.approve(id);
      auto logsBefore = f.a.execute("logs", f.base())["items"].toArray().size();
      auto request = f.write();
      request["month"] = month();
      for (const QString& point : {"after_snapshot", "before_commit"}) {
        f.a.setFailurePoint(point);
        QVERIFY(denied([&] { f.a.execute("settle", request); }));
        f.a.setFailurePoint("");
        QCOMPARE(f.a.execute("settlements", f.base())["items"].toArray().size(), 0);
        QVERIFY(!f.entry(id)["locked"].toBool());
        QCOMPARE(f.a.execute("logs", f.base())["items"].toArray().size(), logsBefore);
      }
      auto result = f.a.execute("settle", request);
      QVERIFY(idOf(result) > 0);
      QCOMPARE(f.a.execute("settle", request), result);
    });
  }
  void voidSettlementRetainsDocumentAndEntryLock() {
    check([&] {
      Fixture f;
      auto id = f.submit();
      f.approve(id);
      auto sid = f.settle();
      auto r = f.write();
      r["id"] = sid;
      r["reason"] = "重新核对";
      f.a.execute("void_settlement", r);
      auto q = f.base();
      q["id"] = sid;
      QCOMPARE(f.a.execute("settlement_detail", q)["status"].toString(), QString("void"));
      QVERIFY(f.entry(id)["locked"].toBool());
      r = f.change(id);
      r["reason"] = "不得解锁";
      QVERIFY(denied([&] { f.a.execute("void_entry", r); }));
      auto second = f.settle();
      QVERIFY(second != sid);
      QCOMPARE(f.a.execute("settlements", f.base())["items"].toArray().size(), 2);
    });
  }
  void settledMonthRejectsBackdatedNewEntry() {
    check([&] {
      Fixture f;
      auto id = f.submit();
      f.approve(id);
      f.settle();
      QVERIFY(denied([&] { f.submit(); }));
    });
  }
  void restartPreservesRandomSharesAndRequestReplay() {
    check([&] {
      QTemporaryDir dir;
      const auto path = dir.filePath("restart.sqlite");
      QJsonObject request, result, base;
      QJsonArray shares;
      {
        Fixture f(path);
        request = f.entryArgs(101);
        result = f.a.execute("submit", request);
        shares = f.entry(idOf(result))["shares"].toArray();
        base = f.base();
      }
      LedgerService restarted(path);
      restarted.execute("login",
                        {{"username", "alice"}, {"password", "Secret-test-password-928!"}});
      QCOMPARE(restarted.execute("submit", request), result);
      auto rows = restarted.execute("entries", base)["items"].toArray();
      QCOMPARE(rows.size(), 1);
      QCOMPARE(rows.first().toObject()["shares"].toArray(), shares);
    });
  }
  void logsAndExportsRequireAdministrator() {
    check([&] {
      Fixture f;
      auto id = f.submit();
      f.approve(id);
      QVERIFY(!f.a.execute("logs", f.base())["items"].toArray().isEmpty());
      f.role(f.bob, "member");
      f.role(f.carol, "reader");
      for (auto* actor : {&f.b, &f.c, &f.outsider}) {
        QVERIFY(denied([&] { actor->execute("logs", f.base()); }));
        for (const QString& type : {"logs", "stats"}) {
          auto q = f.base();
          q["type"] = type;
          q["month"] = month();
          QVERIFY(denied([&] { actor->execute("export", q); }));
        }
      }
      auto q = f.base();
      q["type"] = "logs";
      QVERIFY(!f.a.execute("export", q)["csv"].toString().isEmpty());
      q["type"] = "stats";
      q["month"] = month();
      QVERIFY(!f.a.execute("export", q)["csv"].toString().isEmpty());
    });
  }
};
QTEST_GUILESS_MAIN(LedgerTests)
#include "ledger_tests.moc"
