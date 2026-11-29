#ifndef SRC_LEDGER_SERVICE_H_
#define SRC_LEDGER_SERVICE_H_

#include <QJsonObject>
#include <QString>
#include <memory>
#include <stdexcept>

namespace hajimi {

class DomainError : public std::runtime_error {
 public:
  explicit DomainError(const QString& message) : std::runtime_error(message.toUtf8().constData()) {}
};

// Local application service. execute() throws DomainError on invalid requests.
// Every action checks current membership rather than trusting the UI.
class LedgerService {
 public:
  explicit LedgerService(const QString& database_path);
  ~LedgerService();
  LedgerService(const LedgerService&) = delete;
  LedgerService& operator=(const LedgerService&) = delete;
  QJsonObject execute(const QString& action, const QJsonObject& args = {});
  qint64 userId() const;
  QString userName() const;
  // Tests inject a failure during settlement to verify rollback.
  void setFailurePoint(const QString& point);

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};
}  // namespace hajimi
#endif  // SRC_LEDGER_SERVICE_H_
