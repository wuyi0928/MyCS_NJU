#include "main_window.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QCalendarWidget>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDate>
#include <QDateEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPalette>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTextCharFormat>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <exception>

#include "categories.h"
#include "money.h"
#include "tire_progress.h"

namespace hajimi {
namespace {
QString Tr(const char* text) { return QString::fromUtf8(text); }

void ConfigureDatePicker(QDateEdit* edit, const QString& format) {
  edit->setDisplayFormat(format);
  edit->setCalendarPopup(true);
  // Include the editor padding and dropdown button when reserving text space.
  edit->setMinimumWidth(std::max(190, edit->fontMetrics().horizontalAdvance("8888-88-88") + 72));
  auto* calendar = edit->calendarWidget();
  calendar->setMinimumSize(340, 300);
  calendar->setVerticalHeaderFormat(QCalendarWidget::NoVerticalHeader);
  // The app uses a light content area even when Windows uses a dark theme.
  // Set the popup's full palette, not just QWidget's inherited text color.
  QPalette palette = calendar->palette();
  for (auto group : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
    palette.setColor(group, QPalette::Window, QColor("#ffffff"));
    palette.setColor(group, QPalette::Base, QColor("#ffffff"));
    palette.setColor(group, QPalette::AlternateBase, QColor("#f1f3f4"));
    palette.setColor(group, QPalette::Button, QColor("#eaf0f2"));
    const QColor text(group == QPalette::Disabled ? "#89969c" : "#171b1e");
    palette.setColor(group, QPalette::WindowText, text);
    palette.setColor(group, QPalette::Text, text);
    palette.setColor(group, QPalette::ButtonText, text);
    palette.setColor(group, QPalette::Highlight, QColor("#00d2be"));
    palette.setColor(group, QPalette::HighlightedText, QColor("#111619"));
  }
  calendar->setPalette(palette);
  calendar->setStyleSheet(R"(
    QCalendarWidget { background:#ffffff; color:#171b1e; }
    QCalendarWidget QWidget#qt_calendar_navigationbar { background:#eaf0f2; }
    QCalendarWidget QAbstractItemView {
      background:#ffffff; alternate-background-color:#ffffff; color:#171b1e;
      selection-background-color:#00d2be; selection-color:#111619;
      border:none; outline:none;
    }
    QCalendarWidget QToolButton {
      background:#eaf0f2; color:#171b1e; border:none; padding:6px; min-width:28px;
    }
    QCalendarWidget QToolButton:hover { background:#d9f6f0; }
    QCalendarWidget QMenu { background:#ffffff; color:#171b1e; }
    QCalendarWidget QMenu::item:selected { background:#00d2be; color:#111619; }
    QCalendarWidget QSpinBox { background:#ffffff; color:#171b1e; }
  )");
  QTextCharFormat weekday;
  weekday.setForeground(QColor("#171b1e"));
  // Qt defaults Saturday and Sunday to red; use the same format for all days.
  for (int day = Qt::Monday; day <= Qt::Sunday; ++day) {
    calendar->setWeekdayTextFormat(static_cast<Qt::DayOfWeek>(day), weekday);
  }
  calendar->setHeaderTextFormat(weekday);
  // System dark-theme icons may be white; draw arrows using ButtonText instead.
  if (auto* previous = calendar->findChild<QToolButton*>("qt_calendar_prevmonth")) {
    previous->setArrowType(Qt::LeftArrow);
  }
  if (auto* next = calendar->findChild<QToolButton*>("qt_calendar_nextmonth")) {
    next->setArrowType(Qt::RightArrow);
  }
}

QString StatusName(const QString& status) {
  static const QMap<QString, QString> names = {
      {"pending", Tr("待审核")},   {"approved", Tr("已审核")}, {"rejected", Tr("已驳回")},
      {"withdrawn", Tr("已撤回")}, {"void", Tr("已作废")},     {"active", Tr("有效")}};
  return names.value(status, status);
}

QString RoleName(const QString& role) {
  if (role == "admin")
    return Tr("管理员");
  if (role == "member")
    return Tr("普通记账成员");
  return Tr("只读成员");
}

qint64 Number(const QJsonObject& object, const char* key) {
  return static_cast<qint64>(object.value(key).toDouble());
}

QTableWidget* NewTable(const QStringList& headers) {
  auto* table = new QTableWidget(0, headers.size());
  table->setHorizontalHeaderLabels(headers);
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setAlternatingRowColors(true);
  table->verticalHeader()->hide();
  table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  table->setMinimumHeight(180);
  return table;
}

void SetCell(QTableWidget* table, int row, int column, const QString& value,
             const QJsonObject& data = {}) {
  auto* item = new QTableWidgetItem(value);
  item->setData(Qt::UserRole, data);
  table->setItem(row, column, item);
}

QVBoxLayout* PageLayout(QWidget* page, const QString& title, const QString& description) {
  auto* layout = new QVBoxLayout(page);
  layout->setContentsMargins(24, 20, 24, 20);
  layout->setSpacing(14);
  auto* heading = new QLabel(title);
  heading->setObjectName("pageTitle");
  layout->addWidget(heading);
  auto* hint = new QLabel(description);
  hint->setWordWrap(true);
  hint->setObjectName("hint");
  layout->addWidget(hint);
  return layout;
}

QPushButton* AddButton(QHBoxLayout* layout, const QString& text,
                       const std::function<void()>& clicked, bool primary = false) {
  auto* button = new QPushButton(text);
  button->setMinimumHeight(36);
  if (primary)
    button->setObjectName("primary");
  QObject::connect(button, &QPushButton::clicked, button, clicked);
  layout->addWidget(button);
  return button;
}

QLabel* Metric(QHBoxLayout* row, const QString& title) {
  auto* box = new QFrame;
  box->setObjectName("metric");
  auto* layout = new QVBoxLayout(box);
  layout->addWidget(new QLabel(title));
  auto* value = new QLabel("--");
  value->setObjectName("metricValue");
  layout->addWidget(value);
  row->addWidget(box, 1);
  return value;
}

QString AskReason(QWidget* parent, const QString& title) {
  bool accepted = false;
  const QString reason =
      QInputDialog::getMultiLineText(parent, title, Tr("请填写原因（不可为空）"), {}, &accepted)
          .trimmed();
  if (!accepted)
    return {};
  if (reason.isEmpty())
    throw DomainError(Tr("请填写操作原因。"));
  return reason;
}
}  // namespace

MainWindow::MainWindow(const QString& path, QWidget* parent)
    : QMainWindow(parent), service_(std::make_unique<LedgerService>(path)) {
  setWindowTitle(Tr("哈记米 · 不烧心的流水生活"));
  resize(1320, 850);
  setMinimumSize(1120, 720);
  setStyleSheet(R"(
    QWidget { font-family:'Microsoft YaHei'; font-size:13px; color:#171b1e; }
    QMainWindow,QDialog { background:#f1f3f4; }
    QFrame#sidebar { background:#111619; }
    QLabel#brand { color:white; font-size:28px; font-weight:bold; }
    QLabel#slogan { color:#a9bdc3; }
    QLabel#pageTitle { font-size:24px; font-weight:bold; }
    QLabel#hint { color:#68747b; }
    QFrame#metric { background:white; border-radius:8px; padding:10px; }
    QLabel#metricValue { font-size:25px; font-weight:bold; }
    QPushButton { background:white; border:1px solid #dce4e7; border-radius:5px;
                  padding:7px 13px; min-height:22px; text-align:center; }
    QPushButton:hover { border-color:#007e78; }
    QPushButton#primary { background:#00d2be; color:#111619; border:none;
                         font-weight:bold; }
    QPushButton:disabled { background:#dce3e6; color:#89969c; border:none; }
    QPushButton#nav { background:#111619; color:#c2cdd2; border:none;
                     min-height:30px; }
    QPushButton#nav:checked { background:#00d2be; color:#111619; font-weight:bold; }
    QLineEdit,QComboBox,QDateEdit,QTextEdit { background:white; border:1px solid
      #dce4e7; border-radius:5px; padding:7px; min-height:22px; }
    QTableWidget { background:white; alternate-background-color:#f8fafb;
      border:1px solid #dce4e7; gridline-color:#e3e9ed; }
    QHeaderView::section { background:#eaf0f2; padding:9px; border:none; }
    QTableWidget::item { padding:6px; }
    QTableWidget::item:selected { background:#d9f6f0; color:#111619; }
    QScrollArea { border:none; background:transparent; }
  )");
  buildShell();
  QTimer::singleShot(0, this, [this] {
    if (signIn())
      refreshBooks();
    else
      close();
  });
}

void MainWindow::guarded(const std::function<void()>& action) {
  try {
    action();
  } catch (const std::exception& error) {
    QMessageBox::warning(this, Tr("操作未完成"), QString::fromUtf8(error.what()));
  }
}

QJsonObject MainWindow::request(const QString& action, QJsonObject args) {
  if (book_id_ > 0 && !args.contains("book_id"))
    args["book_id"] = book_id_;
  if (!args.contains("request_id")) {
    args["request_id"] = QUuid::createUuid().toString(QUuid::WithoutBraces);
  }
  return service_->execute(action, args);
}

bool MainWindow::signIn() {
  QDialog dialog(this);
  dialog.setWindowTitle(Tr("哈记米 · 本地账号"));
  dialog.setMinimumWidth(460);
  auto* layout = new QVBoxLayout(&dialog);
  auto* heading = new QLabel(Tr("哈记米"));
  heading->setObjectName("pageTitle");
  layout->addWidget(heading);
  layout->addWidget(new QLabel(Tr("不烧心的流水生活 · 本机多账号，共用本地账本")));
  auto* form = new QFormLayout;
  auto* username = new QLineEdit;
  username->setObjectName("loginUsername");
  username->setPlaceholderText(Tr("输入本地用户名"));
  auto* password = new QLineEdit;
  password->setObjectName("loginPassword");
  password->setEchoMode(QLineEdit::Password);
  form->addRow(Tr("用户名"), username);
  form->addRow(Tr("密码"), password);
  layout->addLayout(form);
  auto* feedback = new QLabel;
  feedback->setWordWrap(true);
  layout->addWidget(feedback);
  auto* actions = new QHBoxLayout;
  auto authenticate = [&](bool registration) {
    try {
      QJsonObject args{{"username", username->text().trimmed()}, {"password", password->text()}};
      if (registration)
        service_->execute("register", args);
      service_->execute("login", args);
      password->clear();
      dialog.accept();
    } catch (const std::exception& error) {
      feedback->setText(QString::fromUtf8(error.what()));
    }
  };
  AddButton(
      actions, Tr("登录"), [&] { authenticate(false); }, true);
  AddButton(actions, Tr("注册并登录"), [&] { authenticate(true); });
  layout->addLayout(actions);
  connect(password, &QLineEdit::returnPressed, &dialog, [&] { authenticate(false); });
  const bool result = dialog.exec() == QDialog::Accepted;
  if (result)
    account_->setText(service_->userName());
  return result;
}

void MainWindow::switchAccount() {
  guarded([&] {
    service_->execute("logout");
    book_id_ = 0;
    role_.clear();
    books_->clear();
    if (!signIn())
      close();
    else
      refreshBooks();
  });
}

void MainWindow::buildShell() {
  auto* center = new QWidget;
  setCentralWidget(center);
  auto* root = new QHBoxLayout(center);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);
  auto* sidebar = new QFrame;
  sidebar->setObjectName("sidebar");
  sidebar->setFixedWidth(205);
  auto* left = new QVBoxLayout(sidebar);
  left->setContentsMargins(15, 24, 15, 20);
  auto* brand = new QLabel(Tr("哈记米  ///"));
  brand->setObjectName("brand");
  left->addWidget(brand);
  auto* slogan = new QLabel(Tr("画账为牢"));
  slogan->setObjectName("slogan");
  left->addWidget(slogan);
  left->addSpacing(28);
  const QStringList titles = {Tr("账本概览"), Tr("收支明细"), Tr("审核中心"),   Tr("统计分析"),
                              Tr("预算管理"), Tr("月度结算"), Tr("成员与权限"), Tr("操作日志")};
  for (int index = 0; index < titles.size(); ++index) {
    auto* button = new QPushButton(titles[index]);
    button->setObjectName("nav");
    button->setCheckable(true);
    connect(button, &QPushButton::clicked, this, [this, index] {
      pages_->setCurrentIndex(index);
      for (int i = 0; i < navigation_.size(); ++i) {
        navigation_[i]->setChecked(i == index);
      }
      guarded([&] { refreshAll(); });
    });
    navigation_.append(button);
    left->addWidget(button);
  }
  left->addStretch();
  auto* local = new QLabel(Tr("本地多账号\n数据保存在本机"));
  local->setObjectName("slogan");
  left->addWidget(local);
  root->addWidget(sidebar);
  auto* right = new QVBoxLayout;
  auto* toolbar = new QHBoxLayout;
  toolbar->setContentsMargins(18, 14, 18, 4);
  books_ = new QComboBox;
  books_->setMinimumWidth(190);
  books_->setObjectName("bookSelector");
  toolbar->addWidget(books_);
  AddButton(toolbar, Tr("创建账本"), [this] { guarded([&] { createBook(); }); });
  AddButton(toolbar, Tr("邀请加入"), [this] { guarded([&] { joinBook(); }); });
  toolbar->addStretch();
  month_ = new QDateEdit(QDate::currentDate());
  ConfigureDatePicker(month_, "yyyy-MM");
  toolbar->addWidget(month_);
  account_ = new QLabel;
  toolbar->addWidget(account_);
  AddButton(toolbar, Tr("切换账号"), [this] { switchAccount(); });
  right->addLayout(toolbar);
  state_ = new QLabel;
  state_->setMargin(10);
  state_->setStyleSheet("background:#e2f7f3;color:#007e78;");
  right->addWidget(state_);
  pages_ = new QStackedWidget;
  pages_->addWidget(buildOverview());
  pages_->addWidget(buildEntries());
  pages_->addWidget(buildReview());
  pages_->addWidget(buildStatistics());
  pages_->addWidget(buildBudgets());
  pages_->addWidget(buildSettlements());
  pages_->addWidget(buildMembers());
  pages_->addWidget(buildLogs());
  right->addWidget(pages_, 1);
  root->addLayout(right, 1);
  navigation_.front()->setChecked(true);
  connect(books_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (refreshing_ || index < 0)
      return;
    book_id_ = books_->itemData(index).toLongLong();
    guarded([&] { refreshAll(); });
  });
  connect(month_, &QDateEdit::dateChanged, this, [this] {
    if (!refreshing_)
      guarded([&] { refreshAll(); });
  });
}

QWidget* MainWindow::buildOverview() {
  auto* page = new QWidget;
  auto* layout = PageLayout(page, Tr("账本概览"),
                            Tr("有效统计与待审预算分开显示；审核和结算不改变历史原账。"));
  auto* metrics = new QHBoxLayout;
  income_ = Metric(metrics, Tr("有效收入"));
  expense_ = Metric(metrics, Tr("有效支出"));
  balance_ = Metric(metrics, Tr("期间结余"));
  pending_ = Metric(metrics, Tr("待审核记录"));
  layout->addLayout(metrics);
  budget_summary_ = new QLabel;
  budget_summary_->setWordWrap(true);
  layout->addWidget(budget_summary_);
  budget_progress_ = new TireProgress;
  layout->addWidget(budget_progress_);
  auto* actions = new QHBoxLayout;
  write_buttons_.append(AddButton(
      actions, Tr("＋ 新增收支"), [this] { guarded([&] { showEntryForm(); }); }, true));
  AddButton(actions, Tr("查看收支"), [this] { navigation_[1]->click(); });
  layout->addLayout(actions);
  auto* instructions =
      new QLabel(Tr("使用顺序\n\n① 创建账本并生成邀请，其他账号加入后默认是管理员。\n"
                    "② 提交收入或支出，可均摊或手动指定；余分随机结果提交后保存。\n"
                    "③ 切换另一账号审核。本人记录不可通过或驳回。\n"
                    "④ 处理完所选月份待审事项，再生成月结快照。\n\n"
                    "预算包含待审支出；超额只提示。每人每账本最多同时5笔待审。"));
  instructions->setWordWrap(true);
  instructions->setStyleSheet("background:white;padding:24px;border-radius:8px;");
  layout->addWidget(instructions, 1);
  return page;
}

QWidget* MainWindow::buildEntries() {
  auto* page = new QWidget;
  auto* layout = PageLayout(page, Tr("收支明细"),
                            Tr("组合查询本账本记录。金额以分精确保存，锁定原账只能关联调整。"));
  auto* filters = new QGridLayout;
  keyword_ = new QLineEdit;
  keyword_->setPlaceholderText(Tr("备注关键词"));
  category_filter_ = new QLineEdit;
  category_filter_->setPlaceholderText(Tr("分类，留空表示全部"));
  status_filter_ = new QComboBox;
  status_filter_->addItem(Tr("全部状态"), "");
  for (const auto& code : {"pending", "approved", "rejected", "withdrawn", "void"}) {
    status_filter_->addItem(StatusName(code), code);
  }
  kind_filter_ = new QComboBox;
  kind_filter_->addItem(Tr("全部收支"), "");
  kind_filter_->addItem(Tr("支出"), "expense");
  kind_filter_->addItem(Tr("收入"), "income");
  member_filter_ = new QComboBox;
  member_filter_->addItem(Tr("全部相关成员"), 0);
  minimum_ = new QLineEdit;
  maximum_ = new QLineEdit;
  minimum_->setPlaceholderText(Tr("最低金额"));
  maximum_->setPlaceholderText(Tr("最高金额"));
  date_from_ = new QDateEdit(QDate::currentDate().addMonths(-12));
  date_to_ = new QDateEdit(QDate::currentDate());
  ConfigureDatePicker(date_from_, "yyyy-MM-dd");
  ConfigureDatePicker(date_to_, "yyyy-MM-dd");
  filters->addWidget(keyword_, 0, 0);
  filters->addWidget(category_filter_, 0, 1);
  filters->addWidget(status_filter_, 0, 2);
  filters->addWidget(kind_filter_, 0, 3);
  filters->addWidget(member_filter_, 0, 4);
  filters->addWidget(date_from_, 1, 0);
  filters->addWidget(date_to_, 1, 1);
  filters->addWidget(minimum_, 1, 2);
  filters->addWidget(maximum_, 1, 3);
  auto* query = new QPushButton(Tr("查询"));
  filters->addWidget(query, 1, 4);
  connect(query, &QPushButton::clicked, this, [this] { guarded([&] { refreshEntries(); }); });
  layout->addLayout(filters);
  entries_ = NewTable({Tr("编号"), Tr("日期 / 分类"), Tr("创建人"), Tr("收支"), Tr("金额"),
                       Tr("状态"), Tr("备注")});
  entries_->setObjectName("entriesTable");
  layout->addWidget(entries_, 1);
  auto* actions = new QHBoxLayout;
  write_buttons_.append(AddButton(
      actions, Tr("新增"), [this] { guarded([&] { showEntryForm(); }); }, true));
  write_buttons_.append(
      AddButton(actions, Tr("修改 / 重提"), [this] { guarded([&] { editSelected(); }); }));
  write_buttons_.append(
      AddButton(actions, Tr("撤回"), [this] { guarded([&] { withdrawSelected(); }); }));
  AddButton(actions, Tr("详情"), [this] { guarded([&] { showDetails(selected(entries_)); }); });
  admin_buttons_.append(
      AddButton(actions, Tr("关联更正"), [this] { guarded([&] { adjustSelected(); }); }));
  admin_buttons_.append(
      AddButton(actions, Tr("整笔作废"), [this] { guarded([&] { voidSelected(); }); }));
  layout->addLayout(actions);
  return page;
}

QWidget* MainWindow::buildReview() {
  auto* page = new QWidget;
  auto* layout = PageLayout(page, Tr("审核中心"),
                            Tr("只有其他管理员能通过或驳回；单管理员账本须先邀请另一管理员。"));
  review_ = NewTable(
      {Tr("编号"), Tr("创建人"), Tr("类别"), Tr("金额"), Tr("日期"), Tr("备注"), Tr("审核权限")});
  layout->addWidget(review_, 1);
  auto* actions = new QHBoxLayout;
  AddButton(actions, Tr("查看分配详情"),
            [this] { guarded([&] { showDetails(selected(review_)); }); });
  admin_buttons_.append(AddButton(
      actions, Tr("审核通过"), [this] { guarded([&] { reviewSelected(true); }); }, true));
  admin_buttons_.append(
      AddButton(actions, Tr("驳回"), [this] { guarded([&] { reviewSelected(false); }); }));
  layout->addLayout(actions);
  return page;
}

QWidget* MainWindow::buildStatistics() {
  auto* page = new QWidget;
  auto* layout = PageLayout(page, Tr("统计分析"),
                            Tr("只计有效已审记录及已审调整；收入和支出分配均来自保存的明细。"));
  categories_ = NewTable({Tr("支出分类"), Tr("有效金额"), Tr("占比")});
  balances_ = NewTable({Tr("成员"), Tr("实付净额"), Tr("承担净额"), Tr("应收 / 应付")});
  auto* tables = new QHBoxLayout;
  tables->addWidget(categories_, 1);
  tables->addWidget(balances_, 2);
  layout->addLayout(tables, 1);
  layout->addWidget(
      new QLabel(Tr("实付净额 = 支出实付 − 收入实收；承担净额 = 支出承担 − 收入受益。\n"
                    "正差额应收，负差额应付；全员净差额合计应为0。")));
  auto* actions = new QHBoxLayout;
  admin_buttons_.append(AddButton(
      actions, Tr("导出统计 CSV"), [this] { guarded([&] { exportCsv("stats"); }); }, true));
  layout->addLayout(actions);
  return page;
}

QWidget* MainWindow::buildBudgets() {
  auto* page = new QWidget;
  auto* layout = PageLayout(page, Tr("预算管理"),
                            Tr("已审核与待审核支出共同占用预算；超预算只提醒，不阻止提交。"));
  budgets_ = NewTable({Tr("预算范围"), Tr("预算"), Tr("占用（含待审）"), Tr("剩余"), Tr("进度")});
  layout->addWidget(budgets_, 1);
  layout->addWidget(
      new QLabel(Tr("待审通过后不重复占用；撤回或驳回释放待审占用。\n"
                    "每人每账本最多5笔待审；待审冲减不提前释放可用预算。")));
  auto* category_hint = new QLabel(
      Tr("分类预算与新增收支使用相同分类。历史自定义分类预算保留展示，新增预算请选择标准分类。"));
  category_hint->setWordWrap(true);
  layout->addWidget(category_hint);
  auto* actions = new QHBoxLayout;
  admin_buttons_.append(AddButton(
      actions, Tr("设置月总 / 分类预算"), [this] { guarded([&] { setBudget(); }); }, true));
  layout->addLayout(actions);
  return page;
}

QWidget* MainWindow::buildSettlements() {
  auto* page = new QWidget;
  auto* layout = PageLayout(page, Tr("月度结算"),
                            Tr("使用上方月份选择器。该月全部待审处理完才允许生成快照。"));
  settlement_hint_ = new QLabel;
  settlement_hint_->setWordWrap(true);
  layout->addWidget(settlement_hint_);
  settlements_ = NewTable({Tr("编号"), Tr("月份"), Tr("状态"), Tr("创建时间"), Tr("作废原因")});
  layout->addWidget(settlements_, 1);
  auto* actions = new QHBoxLayout;
  settlement_button_ = AddButton(
      actions, Tr("生成所选月份结算"), [this] { guarded([&] { generateSettlement(); }); }, true);
  admin_buttons_.append(settlement_button_);
  AddButton(actions, Tr("查看历史快照"), [this] { guarded([&] { showSettlement(); }); });
  admin_buttons_.append(
      AddButton(actions, Tr("作废结算单"), [this] { guarded([&] { voidSettlement(); }); }));
  layout->addLayout(actions);
  return page;
}

QWidget* MainWindow::buildMembers() {
  auto* page = new QWidget;
  auto* layout = PageLayout(page, Tr("成员与权限"),
                            Tr("新成员默认管理员并拥有全部管理权限；保留普通和只读角色。"));
  members_ = NewTable({Tr("用户编号"), Tr("用户名"), Tr("账本角色")});
  layout->addWidget(members_, 1);
  layout->addWidget(
      new QLabel(Tr("至少保留一名管理员。管理员可记账，不可审核本人收支和调整。\n"
                    "此版本为本地多账号协作；邀请码只用于同一台电脑的账号。")));
  auto* actions = new QHBoxLayout;
  admin_buttons_.append(AddButton(
      actions, Tr("生成24小时邀请"), [this] { guarded([&] { generateInvitation(); }); }, true));
  admin_buttons_.append(
      AddButton(actions, Tr("设置角色 / 转让"), [this] { guarded([&] { changeRole(); }); }));
  layout->addLayout(actions);
  return page;
}

QWidget* MainWindow::buildLogs() {
  auto* page = new QWidget;
  auto* layout = PageLayout(page, Tr("操作日志"),
                            Tr("成功业务与日志同事务保存。无删除入口，日志不记录密码。"));
  logs_ = NewTable({Tr("时间"), Tr("操作人"), Tr("动作"), Tr("对象"), Tr("详情")});
  layout->addWidget(logs_, 1);
  auto* actions = new QHBoxLayout;
  admin_buttons_.append(AddButton(
      actions, Tr("导出日志 CSV"), [this] { guarded([&] { exportCsv("logs"); }); }, true));
  layout->addLayout(actions);
  return page;
}

QString MainWindow::month() const { return month_->date().toString("yyyy-MM"); }
bool MainWindow::isAdmin() const { return role_ == "admin"; }
bool MainWindow::canWrite() const { return role_ == "admin" || role_ == "member"; }

QJsonArray MainWindow::members() const {
  return service_->execute("members", {{"book_id", book_id_}}).value("items").toArray();
}

QJsonObject MainWindow::selected(QTableWidget* table) const {
  const int row = table->currentRow();
  if (row < 0 || !table->item(row, 0)) {
    throw DomainError(Tr("请先选择一条记录。"));
  }
  return table->item(row, 0)->data(Qt::UserRole).toJsonObject();
}

void MainWindow::refreshBooks(qint64 preferred) {
  const QJsonArray items = service_->execute("books").value("items").toArray();
  refreshing_ = true;
  books_->clear();
  int selection = 0;
  for (const auto& value : items) {
    const auto object = value.toObject();
    const qint64 id = Number(object, "id");
    if (id == preferred || (preferred == 0 && id == book_id_))
      selection = books_->count();
    books_->addItem(object.value("name").toString(), id);
  }
  if (!items.isEmpty())
    books_->setCurrentIndex(selection);
  book_id_ = books_->currentData().toLongLong();
  refreshing_ = false;
  guarded([&] { refreshAll(); });
}

void MainWindow::refreshAll() {
  if (refreshing_)
    return;
  if (book_id_ <= 0) {
    state_->setText(Tr("还没有账本，请先创建，或使用另一个账号生成的邀请码加入。"));
    pages_->setEnabled(false);
    return;
  }
  const auto books = service_->execute("books").value("items").toArray();
  role_.clear();
  for (const auto& value : books) {
    const auto book = value.toObject();
    if (Number(book, "id") == book_id_)
      role_ = book.value("role").toString();
  }
  if (role_.isEmpty()) {
    pages_->setEnabled(false);
    throw DomainError(Tr("你已经没有该账本的访问权限，请重新选择。"));
  }
  pages_->setEnabled(true);
  for (auto* button : write_buttons_)
    button->setEnabled(canWrite());
  for (auto* button : admin_buttons_)
    button->setEnabled(isAdmin());
  for (int i : {2, 4, 5, 6, 7})
    navigation_[i]->setVisible(isAdmin());
  if (!isAdmin() && QList<int>{2, 4, 5, 6, 7}.contains(pages_->currentIndex())) {
    pages_->setCurrentIndex(0);
    navigation_[0]->setChecked(true);
  }
  state_->setText(QString("%1  /  %2  /  %3  /  %4")
                      .arg(books_->currentText(), service_->userName(), RoleName(role_), month()));
  const auto stats = request("stats", {{"month", month()}});
  income_->setText(FormatMoney(Number(stats, "income_cents")));
  expense_->setText(FormatMoney(Number(stats, "expense_cents")));
  balance_->setText(FormatMoney(Number(stats, "balance_cents")));
  pending_->setText(QString::number(Number(stats, "pending_count")) + Tr(" 笔"));
  // Keep the related-member filter selected when refreshing.
  const auto previous_member = member_filter_->currentData();
  member_filter_->clear();
  member_filter_->addItem(Tr("全部相关成员"), 0);
  for (const auto& value : members()) {
    const auto person = value.toObject();
    member_filter_->addItem(person.value("username").toString(), Number(person, "id"));
  }
  const int previous_index = member_filter_->findData(previous_member);
  if (previous_index >= 0)
    member_filter_->setCurrentIndex(previous_index);
  refreshEntries();
  refreshStatistics();
  if (isAdmin()) {
    refreshReview();
    refreshBudgets();
    refreshSettlements();
    refreshMembers();
    refreshLogs();
  } else {
    budget_summary_->setText(Tr("查看有效收支统计；预算设置由管理员管理。"));
    budget_progress_->setRatio(0);
  }
}

void MainWindow::refreshEntries() {
  QJsonObject filters{{"keyword", keyword_->text().trimmed()},
                      {"category", category_filter_->text().trimmed()},
                      {"status", status_filter_->currentData().toString()},
                      {"kind", kind_filter_->currentData().toString()},
                      {"date_from", date_from_->date().toString(Qt::ISODate)},
                      {"date_to", date_to_->date().toString(Qt::ISODate)}};
  if (date_from_->date() > date_to_->date()) {
    throw DomainError(Tr("起始日期不能晚于结束日期。"));
  }
  const auto member = member_filter_->currentData().toLongLong();
  if (member > 0)
    filters["member_id"] = member;
  if (!minimum_->text().trimmed().isEmpty()) {
    filters["min_cents"] = ParseMoney(minimum_->text(), true);
  }
  if (!maximum_->text().trimmed().isEmpty()) {
    filters["max_cents"] = ParseMoney(maximum_->text(), true);
  }
  const auto items = request("entries", filters).value("items").toArray();
  entries_->setRowCount(items.size());
  for (int row = 0; row < items.size(); ++row) {
    const auto entry = items[row].toObject();
    QString status = StatusName(entry.value("status").toString());
    if (entry.value("locked").toBool())
      status += Tr(" · 已锁定");
    if (entry.value("corrected").toBool())
      status += Tr(" · 已更正");
    QString kind = entry.value("kind") == "income" ? Tr("收入") : Tr("支出");
    if (Number(entry, "original_id") > 0)
      kind += Tr("调整");
    SetCell(entries_, row, 0, QString::number(Number(entry, "id")), entry);
    SetCell(entries_, row, 1,
            entry.value("date").toString() + " / " + entry.value("category").toString());
    SetCell(entries_, row, 2, entry.value("creator").toString());
    SetCell(entries_, row, 3, kind);
    SetCell(entries_, row, 4, FormatMoney(Number(entry, "cents")));
    SetCell(entries_, row, 5, status);
    SetCell(entries_, row, 6, entry.value("memo").toString());
  }
}

void MainWindow::refreshReview() {
  const auto items = request("entries", {{"status", "pending"}}).value("items").toArray();
  review_->setRowCount(items.size());
  for (int row = 0; row < items.size(); ++row) {
    const auto entry = items[row].toObject();
    SetCell(review_, row, 0, QString::number(Number(entry, "id")), entry);
    SetCell(review_, row, 1, entry.value("creator").toString());
    QString description = entry.value("kind") == "income" ? Tr("收入") : Tr("支出");
    if (Number(entry, "original_id") > 0) {
      description += Number(entry, "direction") < 0 ? Tr("冲减") : Tr("补记");
      description += Tr("（原账 %1）").arg(Number(entry, "original_id"));
    }
    SetCell(review_, row, 2, description + " / " + entry.value("category").toString());
    SetCell(review_, row, 3, FormatMoney(Number(entry, "cents")));
    SetCell(review_, row, 4, entry.value("date").toString());
    SetCell(review_, row, 5, entry.value("memo").toString());
    SetCell(review_, row, 6,
            Number(entry, "creator_id") == service_->userId() ? Tr("本人记录，不可审核")
                                                              : Tr("可审核"));
  }
}

void MainWindow::refreshStatistics() {
  const auto data = request("stats", {{"month", month()}});
  const auto cats = data.value("categories").toArray();
  categories_->setRowCount(cats.size());
  for (int row = 0; row < cats.size(); ++row) {
    const auto item = cats[row].toObject();
    SetCell(categories_, row, 0, item.value("category").toString());
    SetCell(categories_, row, 1, FormatMoney(Number(item, "cents")));
    const auto total = Number(data, "expense_cents");
    auto* progress = new TireProgress;
    progress->setRatio(total > 0 ? static_cast<double>(Number(item, "cents")) / total : 0);
    categories_->setCellWidget(row, 2, progress);
  }
  const auto items = data.value("members").toArray();
  balances_->setRowCount(items.size());
  for (int row = 0; row < items.size(); ++row) {
    const auto item = items[row].toObject();
    SetCell(balances_, row, 0, item.value("username").toString());
    SetCell(balances_, row, 1, FormatMoney(Number(item, "paid_cents")));
    SetCell(balances_, row, 2, FormatMoney(Number(item, "share_cents")));
    SetCell(balances_, row, 3, FormatMoney(Number(item, "net_cents")));
  }
}

void MainWindow::refreshBudgets() {
  const auto items = request("budgets", {{"month", month()}}).value("items").toArray();
  budgets_->setRowCount(items.size());
  bool total_found = false;
  for (int row = 0; row < items.size(); ++row) {
    const auto item = items[row].toObject();
    const QString category = item.value("category").toString();
    const auto limit = Number(item, "cents");
    const auto used = Number(item, "used_cents");
    const QString scope = category.isEmpty()                     ? Tr("月总预算")
                          : EntryCategories().contains(category) ? category
                                                                 : Tr("历史分类：%1").arg(category);
    SetCell(budgets_, row, 0, scope);
    SetCell(budgets_, row, 1, FormatMoney(limit));
    SetCell(budgets_, row, 2, FormatMoney(used));
    SetCell(budgets_, row, 3, FormatMoney(limit - used));
    auto* progress = new TireProgress;
    const double ratio = limit > 0 ? static_cast<double>(used) / limit : (used > 0 ? 1 : 0);
    progress->setRatio(ratio);
    budgets_->setCellWidget(row, 4, progress);
    if (category.isEmpty()) {
      total_found = true;
      budget_summary_->setText(Tr("本月预算占用（含待审） %1 / %2；超额仍可提交")
                                   .arg(FormatMoney(used), FormatMoney(limit)));
      budget_progress_->setRatio(ratio);
    }
  }
  if (!total_found) {
    budget_summary_->setText(Tr("尚未设置本月总预算。"));
    budget_progress_->setRatio(0);
  }
}

void MainWindow::refreshSettlements() {
  const auto items = request("settlements").value("items").toArray();
  settlements_->setRowCount(items.size());
  bool exists = false;
  for (int row = 0; row < items.size(); ++row) {
    const auto item = items[row].toObject();
    const auto status = item.value("status").toString();
    if (item.value("month").toString() == month() && status == "active")
      exists = true;
    SetCell(settlements_, row, 0, QString::number(Number(item, "id")), item);
    SetCell(settlements_, row, 1, item.value("month").toString());
    SetCell(settlements_, row, 2, StatusName(status));
    SetCell(settlements_, row, 3, item.value("created_at").toString());
    SetCell(settlements_, row, 4, item.value("reason").toString());
  }
  const auto stats = request("stats", {{"month", month()}});
  const qint64 pending = Number(stats, "pending_count");
  settlement_button_->setEnabled(isAdmin() && !exists && pending == 0);
  if (exists)
    settlement_hint_->setText(Tr("该月已有有效结算单，请查看历史快照。"));
  else if (pending > 0)
    settlement_hint_->setText(Tr("该月还有 %1 笔待审收支或调整，处理完才可结算。").arg(pending));
  else
    settlement_hint_->setText(Tr("该月待审已清空，可生成快照；空数据不能结算。"));
}

void MainWindow::refreshMembers() {
  const auto items = members();
  members_->setRowCount(items.size());
  for (int row = 0; row < items.size(); ++row) {
    const auto item = items[row].toObject();
    SetCell(members_, row, 0, QString::number(Number(item, "id")), item);
    SetCell(members_, row, 1, item.value("username").toString());
    SetCell(members_, row, 2, RoleName(item.value("role").toString()));
  }
}

void MainWindow::refreshLogs() {
  const auto items = request("logs").value("items").toArray();
  logs_->setRowCount(items.size());
  for (int row = 0; row < items.size(); ++row) {
    const auto item = items[row].toObject();
    SetCell(logs_, row, 0, item.value("created_at").toString());
    SetCell(logs_, row, 1, item.value("actor").toString());
    SetCell(logs_, row, 2, item.value("action").toString());
    SetCell(logs_, row, 3, item.value("object_id").toVariant().toString());
    SetCell(logs_, row, 4, item.value("detail").toString());
  }
}

void MainWindow::createBook() {
  bool accepted = false;
  const QString name = QInputDialog::getText(this, Tr("创建共享账本"), Tr("账本名称"),
                                             QLineEdit::Normal, Tr("呢喃小屋"), &accepted);
  if (!accepted)
    return;
  const auto result = request("create_book", {{"name", name.trimmed()}});
  refreshBooks(Number(result, "id"));
}

void MainWindow::joinBook() {
  bool accepted = false;
  const QString code = QInputDialog::getText(this, Tr("邀请加入"), Tr("输入24小时内有效的邀请码"),
                                             QLineEdit::Normal, {}, &accepted);
  if (!accepted)
    return;
  const auto result = request("join", {{"code", code.trimmed()}});
  refreshBooks(Number(result, "id"));
}

void MainWindow::generateInvitation() {
  const auto result = request("invite");
  const auto code = result.value("code").toString();
  QApplication::clipboard()->setText(code);
  QMessageBox::information(
      this, Tr("邀请码已复制"),
      Tr("邀请码：%1\n到期：%2\n切换其他本地账号，点击邀请加入。\n新成员默认管理员。")
          .arg(code, result.value("expires_at").toString()));
  refreshLogs();
}

void MainWindow::changeRole() {
  const auto person = selected(members_);
  const QStringList roles = {Tr("管理员"), Tr("普通记账成员"), Tr("只读成员")};
  const QStringList codes = {"admin", "member", "reader"};
  bool accepted = false;
  const auto chosen = QInputDialog::getItem(
      this, Tr("设置角色"), person.value("username").toString(), roles,
      std::max(0, static_cast<int>(codes.indexOf(person.value("role").toString()))), false,
      &accepted);
  if (!accepted)
    return;
  request("set_role", {{"user_id", Number(person, "id")}, {"role", codes[roles.indexOf(chosen)]}});
  refreshAll();
}

void MainWindow::setBudget() {
  QDialog dialog(this);
  dialog.setWindowTitle(Tr("设置预算"));
  dialog.setMinimumWidth(460);
  auto* form = new QFormLayout(&dialog);
  auto* type = new QComboBox;
  type->addItem(Tr("月总预算"));
  type->addItem(Tr("分类预算"));
  auto* category = new QComboBox;
  category->addItems(EntryCategories());
  category->setEnabled(false);
  connect(type, &QComboBox::currentIndexChanged, &dialog,
          [category](int index) { category->setEnabled(index == 1); });
  auto* amount = new QLineEdit;
  amount->setPlaceholderText("2000.00");
  form->addRow(Tr("月份"), new QLabel(month()));
  form->addRow(Tr("预算类型"), type);
  form->addRow(Tr("分类"), category);
  form->addRow(Tr("金额"), amount);
  auto* hint =
      new QLabel(Tr("月总预算统计全部支出；分类预算统计所选分类。\n"
                    "再次设置相同月份和范围，会更新已有金额。"));
  hint->setWordWrap(true);
  form->addRow(hint);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  form->addRow(buttons);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
    guarded([&] {
      request("set_budget",
              {{"month", month()},
               {"category", type->currentIndex() == 0 ? QString() : category->currentText()},
               {"cents", ParseMoney(amount->text(), true)}});
      dialog.accept();
    });
  });
  if (dialog.exec() == QDialog::Accepted)
    refreshAll();
}

void MainWindow::generateSettlement() {
  if (QMessageBox::question(this, Tr("生成月结快照"),
                            Tr("结算 %1？成功后关联原账持续锁定，快照不会覆盖。").arg(month())) !=
      QMessageBox::Yes)
    return;
  const auto result = request("settle", {{"month", month()}});
  QMessageBox::information(this, Tr("结算成功"), Tr("已生成结算单 %1").arg(Number(result, "id")));
  refreshAll();
}

void MainWindow::showSettlement() {
  const auto row = selected(settlements_);
  const auto data = request("settlement_detail", {{"id", Number(row, "id")}});
  QDialog dialog(this);
  dialog.resize(780, 520);
  dialog.setWindowTitle(Tr("历史结算快照"));
  auto* layout = new QVBoxLayout(&dialog);
  layout->addWidget(new QLabel(data.value("month").toString() + " / " +
                               StatusName(data.value("status").toString())));
  auto* table = NewTable({Tr("成员"), Tr("实付净额"), Tr("承担净额"), Tr("净差额")});
  const auto items = data.value("items").toArray();
  table->setRowCount(items.size());
  qint64 total = 0;
  for (int row_index = 0; row_index < items.size(); ++row_index) {
    const auto item = items[row_index].toObject();
    SetCell(table, row_index, 0, item.value("username").toString());
    SetCell(table, row_index, 1, FormatMoney(Number(item, "paid_cents")));
    SetCell(table, row_index, 2, FormatMoney(Number(item, "share_cents")));
    SetCell(table, row_index, 3, FormatMoney(Number(item, "net_cents")));
    total += Number(item, "net_cents");
  }
  layout->addWidget(table);
  layout->addWidget(
      new QLabel(Tr("净差额合计 %1；此处读取保存快照，不重新计算历史。").arg(FormatMoney(total))));
  dialog.exec();
}

void MainWindow::voidSettlement() {
  const auto row = selected(settlements_);
  const auto reason = AskReason(this, Tr("作废结算单，原账仍锁定"));
  if (reason.isEmpty())
    return;
  request("void_settlement", {{"id", Number(row, "id")}, {"reason", reason}});
  refreshAll();
}

void MainWindow::exportCsv(const QString& type) {
  const auto result = request("export", {{"type", type}, {"month", month()}});
  const QString file = QFileDialog::getSaveFileName(
      this, Tr("导出CSV"), QString("%1-%2.csv").arg(type, month()), "CSV (*.csv)");
  if (file.isEmpty())
    return;
  QFile output(file);
  if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    throw DomainError(Tr("无法写入导出文件。"));
  }
  QByteArray bytes = result.value("csv").toString().toUtf8();
  if (!bytes.startsWith(QByteArray::fromHex("efbbbf"))) {
    bytes.prepend(QByteArray::fromHex("efbbbf"));
  }
  if (output.write(bytes) != bytes.size())
    throw DomainError(Tr("导出写入不完整。"));
  output.close();
  QMessageBox::information(this, Tr("导出完成"), file);
}

void MainWindow::showDetails(const QJsonObject& entry) {
  QDialog dialog(this);
  dialog.setWindowTitle(Tr("记录及分配详情"));
  dialog.resize(700, 550);
  auto* layout = new QVBoxLayout(&dialog);
  auto* details = new QTextEdit;
  details->setReadOnly(true);
  QString text = Tr("记录 %1\n创建人 %2\n金额 %3\n状态 %4\n日期 %5\n备注 %6\n版本 %7\n")
                     .arg(Number(entry, "id"))
                     .arg(entry.value("creator").toString())
                     .arg(FormatMoney(Number(entry, "cents")))
                     .arg(StatusName(entry.value("status").toString()))
                     .arg(entry.value("date").toString(), entry.value("memo").toString())
                     .arg(Number(entry, "version"));
  if (Number(entry, "original_id") > 0) {
    text += Tr("关联原账 %1；方向 %2\n")
                .arg(Number(entry, "original_id"))
                .arg(Number(entry, "direction") < 0 ? Tr("冲减") : Tr("补记"));
  }
  if (entry.value("locked").toBool()) {
    text += Tr("此记录曾成功结算，结算单作废也不开放直接修改。\n");
  }
  text += Tr("\n保存的承担 / 受益金额\n");
  for (const auto& value : entry.value("shares").toArray()) {
    const auto share = value.toObject();
    text += share.value("username").toString() + "  " + FormatMoney(Number(share, "cents")) + "\n";
  }
  text += Tr("\n关联调整\n");
  const auto all = request("entries").value("items").toArray();
  const qint64 original_id =
      Number(entry, "original_id") > 0 ? Number(entry, "original_id") : Number(entry, "id");
  for (const auto& value : all) {
    const auto adjustment = value.toObject();
    if (Number(adjustment, "original_id") != original_id)
      continue;
    text += QString("#%1 %2 %3 %4\n")
                .arg(Number(adjustment, "id"))
                .arg(Number(adjustment, "direction") < 0 ? Tr("冲减") : Tr("补记"))
                .arg(FormatMoney(Number(adjustment, "cents")))
                .arg(StatusName(adjustment.value("status").toString()));
  }
  details->setPlainText(text);
  layout->addWidget(details);
  dialog.exec();
}

void MainWindow::editSelected() {
  const auto entry = selected(entries_);
  if (Number(entry, "creator_id") != service_->userId()) {
    throw DomainError(Tr("只能修改本人允许状态的未审记录。"));
  }
  showEntryForm(entry);
}

void MainWindow::adjustSelected() {
  const auto entry = selected(entries_);
  if (entry.value("status") != "approved" || Number(entry, "original_id") != 0) {
    throw DomainError(Tr("请选择已审核的原始收支创建关联调整。"));
  }
  showEntryForm(entry, true);
}

void MainWindow::withdrawSelected() {
  const auto entry = selected(entries_);
  if (QMessageBox::question(this, Tr("撤回待审记录"),
                            Tr("撤回选中的本人记录？保留历史并释放待审名额。")) != QMessageBox::Yes)
    return;
  request("withdraw", {{"id", Number(entry, "id")}, {"version", Number(entry, "version")}});
  refreshAll();
}

void MainWindow::voidSelected() {
  const auto entry = selected(entries_);
  const auto reason = AskReason(this, Tr("整笔作废，保留历史"));
  if (reason.isEmpty())
    return;
  request("void_entry",
          {{"id", Number(entry, "id")}, {"version", Number(entry, "version")}, {"reason", reason}});
  refreshAll();
}

void MainWindow::reviewSelected(bool approve) {
  const auto entry = selected(review_);
  if (Number(entry, "creator_id") == service_->userId()) {
    throw DomainError(Tr("本人创建的收支或调整必须由其他管理员审核。"));
  }
  QString reason;
  if (!approve) {
    reason = AskReason(this, Tr("驳回记录"));
    if (reason.isEmpty())
      return;
  }
  request("review", {{"id", Number(entry, "id")},
                     {"version", Number(entry, "version")},
                     {"approve", approve},
                     {"reason", reason}});
  refreshAll();
}

void MainWindow::showEntryForm(const QJsonObject& entry, bool adjustment) {
  if (!canWrite())
    throw DomainError(Tr("只读成员不能提交收支。"));
  const bool editing = !entry.isEmpty() && !adjustment;
  QDialog dialog(this);
  dialog.resize(820, 740);
  dialog.setWindowTitle(adjustment ? Tr("关联更正，原账保持不变")
                        : editing  ? Tr("修改或重新提交")
                                   : Tr("新增收支"));
  auto* layout = new QVBoxLayout(&dialog);
  auto* form = new QFormLayout;
  auto* kind = new QComboBox;
  kind->addItem(Tr("支出"), "expense");
  kind->addItem(Tr("收入"), "income");
  if (entry.value("kind") == "income")
    kind->setCurrentIndex(1);
  kind->setEnabled(!adjustment);
  auto* amount = new QLineEdit;
  amount->setObjectName("entryAmount");
  amount->setPlaceholderText(Tr("0.01 至 1000000.00"));
  if (editing)
    amount->setText(QString::number(Number(entry, "cents") / 100.0, 'f', 2));
  auto* category = new QComboBox;
  for (const auto& name : EntryCategories()) {
    category->addItem(name, name);
  }
  if (!entry.isEmpty()) {
    const auto original_category = entry.value("category").toString();
    if (!EntryCategories().contains(original_category)) {
      category->addItem(Tr("历史分类：%1（保留）").arg(original_category), original_category);
      auto* hint =
          new QLabel(Tr("此记录使用历史自定义分类，可保留原分类或改选标准分类；"
                        "关联更正继续沿用原账分类。"));
      hint->setWordWrap(true);
      layout->addWidget(hint);
    }
    category->setCurrentIndex(category->findData(original_category));
  }
  category->setEnabled(!adjustment);
  auto* date = new QDateEdit(QDate::currentDate());
  ConfigureDatePicker(date, "yyyy-MM-dd");
  if (editing)
    date->setDate(QDate::fromString(entry.value("date").toString(), Qt::ISODate));
  date->setEnabled(!adjustment);
  auto* payer = new QComboBox;
  auto* memo = new QLineEdit;
  memo->setPlaceholderText(adjustment ? Tr("填写更正原因") : Tr("这笔收支用来做什么"));
  if (editing)
    memo->setText(entry.value("memo").toString());
  auto* split = new QComboBox;
  split->addItem(Tr("均摊，余分随机并保存"), "equal");
  split->addItem(Tr("手动指定每人金额"), "manual");
  if (editing)
    split->setCurrentIndex(1);
  auto* direction = new QComboBox;
  direction->addItem(Tr("补记"), 1);
  direction->addItem(Tr("冲减"), -1);
  form->addRow(Tr("类型"), kind);
  form->addRow(Tr("金额（元）"), amount);
  form->addRow(Tr("分类"), category);
  form->addRow(Tr("日期"), date);
  form->addRow(Tr("实际付款 / 收款人"), payer);
  form->addRow(adjustment ? Tr("更正原因") : Tr("备注"), memo);
  form->addRow(Tr("分配方式"), split);
  if (adjustment)
    form->addRow(Tr("调整方向"), direction);
  layout->addLayout(form);
  auto* shares = new QTableWidget(0, 3);
  shares->setHorizontalHeaderLabels({Tr("参与"), Tr("成员"), Tr("手动金额（元）")});
  shares->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  shares->verticalHeader()->hide();
  const auto people = members();
  int selected_payer = 0;
  for (const auto& value : people) {
    const auto person = value.toObject();
    if (person.value("role") == "reader")
      continue;
    const qint64 id = Number(person, "id");
    const int row = shares->rowCount();
    shares->insertRow(row);
    auto* tick = new QTableWidgetItem;
    tick->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
    tick->setCheckState(Qt::Checked);
    tick->setData(Qt::UserRole, id);
    shares->setItem(row, 0, tick);
    auto* name = new QTableWidgetItem(person.value("username").toString());
    name->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    shares->setItem(row, 1, name);
    auto* value_item = new QTableWidgetItem("0.00");
    if (editing) {
      tick->setCheckState(Qt::Unchecked);
      for (const auto& original_value : entry.value("shares").toArray()) {
        const auto share = original_value.toObject();
        if (Number(share, "user_id") == id) {
          tick->setCheckState(Qt::Checked);
          value_item->setText(QString::number(Number(share, "cents") / 100.0, 'f', 2));
        }
      }
    }
    shares->setItem(row, 2, value_item);
    payer->addItem(person.value("username").toString(), id);
    if (id == (entry.isEmpty() ? service_->userId() : Number(entry, "payer_id"))) {
      selected_payer = payer->count() - 1;
    }
  }
  payer->setCurrentIndex(selected_payer);
  payer->setEnabled(!adjustment);
  layout->addWidget(shares, 1);
  auto* hint =
      new QLabel(Tr("勾选承担 / 受益成员。均摊在成功提交时抽取余分并保存，可在记录详情中查看。\n"
                    "手动模式逐人填金额，合计必须等于总额；超预算仍可提交，待审5笔上限不可突破。"));
  hint->setWordWrap(true);
  layout->addWidget(hint);
  auto update_mode = [=] {
    const bool manual = split->currentData() == "manual";
    for (int row = 0; row < shares->rowCount(); ++row) {
      shares->item(row, 2)->setFlags(manual ? Qt::ItemIsEnabled | Qt::ItemIsSelectable |
                                                  Qt::ItemIsEditable
                                            : Qt::ItemIsSelectable);
    }
  };
  connect(split, &QComboBox::currentIndexChanged, &dialog, [=] { update_mode(); });
  update_mode();
  auto* actions = new QHBoxLayout;
  const QString request_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  AddButton(
      actions, Tr("提交审核"),
      [&] {
        guarded([&] {
          QJsonArray allocations;
          for (int row = 0; row < shares->rowCount(); ++row) {
            if (shares->item(row, 0)->checkState() != Qt::Checked)
              continue;
            QJsonObject share{{"user_id", shares->item(row, 0)->data(Qt::UserRole).toLongLong()}};
            if (split->currentData() == "manual") {
              share["cents"] = ParseMoney(shares->item(row, 2)->text(), true);
            }
            allocations.append(share);
          }
          QJsonObject args{{"kind", kind->currentData().toString()},
                           {"cents", ParseMoney(amount->text())},
                           {"category", category->currentData().toString()},
                           {"date", date->date().toString(Qt::ISODate)},
                           {"memo", memo->text().trimmed()},
                           {"payer_id", payer->currentData().toLongLong()},
                           {"split", split->currentData().toString()},
                           {"shares", allocations},
                           {"request_id", request_id}};
          if (adjustment) {
            args["original_id"] = Number(entry, "id");
            args["direction"] = direction->currentData().toInt();
          }
          if (editing) {
            args["id"] = Number(entry, "id");
            args["version"] = Number(entry, "version");
          }
          const auto result = request(editing ? "edit" : "submit", args);
          if (!result.value("warning").toString().isEmpty()) {
            QMessageBox::information(&dialog, Tr("已提交，预算提醒"),
                                     result.value("warning").toString());
          }
          dialog.accept();
        });
      },
      true);
  AddButton(actions, Tr("取消"), [&] { dialog.reject(); });
  layout->addLayout(actions);
  if (dialog.exec() == QDialog::Accepted)
    refreshAll();
}
}  // namespace hajimi
