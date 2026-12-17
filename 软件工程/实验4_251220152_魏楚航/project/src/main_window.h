#ifndef SRC_MAIN_WINDOW_H_
#define SRC_MAIN_WINDOW_H_

#include <QJsonArray>
#include <QMainWindow>
#include <functional>
#include <memory>

#include "ledger_service.h"

class QComboBox;
class QDateEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QVBoxLayout;

namespace hajimi {
class TireProgress;

class MainWindow : public QMainWindow {
 public:
  explicit MainWindow(const QString& database_path, QWidget* parent = nullptr);

 private:
  bool signIn();
  void switchAccount();
  void buildShell();
  QWidget* buildOverview();
  QWidget* buildEntries();
  QWidget* buildReview();
  QWidget* buildStatistics();
  QWidget* buildBudgets();
  QWidget* buildSettlements();
  QWidget* buildMembers();
  QWidget* buildLogs();
  void refreshBooks(qint64 preferred = 0);
  void refreshAll();
  void refreshEntries();
  void refreshReview();
  void refreshStatistics();
  void refreshBudgets();
  void refreshSettlements();
  void refreshMembers();
  void refreshLogs();
  void showEntryForm(const QJsonObject& entry = {}, bool adjustment = false);
  void showDetails(const QJsonObject& entry);
  void editSelected();
  void adjustSelected();
  void withdrawSelected();
  void voidSelected();
  void reviewSelected(bool approve);
  void createBook();
  void joinBook();
  void generateInvitation();
  void changeRole();
  void setBudget();
  void generateSettlement();
  void showSettlement();
  void voidSettlement();
  void exportCsv(const QString& type);
  QJsonObject request(const QString& action, QJsonObject args = {});
  QJsonObject selected(QTableWidget* table) const;
  QJsonArray members() const;
  QString month() const;
  bool canWrite() const;
  bool isAdmin() const;
  void guarded(const std::function<void()>& action);

  std::unique_ptr<LedgerService> service_;
  qint64 book_id_ = 0;
  QString role_;
  bool refreshing_ = false;
  QComboBox* books_ = nullptr;
  QDateEdit* month_ = nullptr;
  QLabel* account_ = nullptr;
  QLabel* state_ = nullptr;
  QStackedWidget* pages_ = nullptr;
  QList<QPushButton*> navigation_;
  QTableWidget* entries_ = nullptr;
  QTableWidget* review_ = nullptr;
  QTableWidget* categories_ = nullptr;
  QTableWidget* balances_ = nullptr;
  QTableWidget* budgets_ = nullptr;
  QTableWidget* settlements_ = nullptr;
  QTableWidget* members_ = nullptr;
  QTableWidget* logs_ = nullptr;
  QLineEdit* keyword_ = nullptr;
  QLineEdit* category_filter_ = nullptr;
  QLineEdit* minimum_ = nullptr;
  QLineEdit* maximum_ = nullptr;
  QComboBox* status_filter_ = nullptr;
  QComboBox* kind_filter_ = nullptr;
  QComboBox* member_filter_ = nullptr;
  QDateEdit* date_from_ = nullptr;
  QDateEdit* date_to_ = nullptr;
  QLabel* income_ = nullptr;
  QLabel* expense_ = nullptr;
  QLabel* balance_ = nullptr;
  QLabel* pending_ = nullptr;
  QLabel* budget_summary_ = nullptr;
  QLabel* settlement_hint_ = nullptr;
  QPushButton* settlement_button_ = nullptr;
  TireProgress* budget_progress_ = nullptr;
  QList<QPushButton*> write_buttons_;
  QList<QPushButton*> admin_buttons_;
};
}  // namespace hajimi
#endif  // SRC_MAIN_WINDOW_H_
