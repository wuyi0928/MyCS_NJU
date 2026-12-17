#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QMessageBox>
#include <QStandardPaths>
#include <exception>

#include "main_window.h"

int main(int argc, char* argv[]) {
  QApplication application(argc, argv);
  QApplication::setApplicationName("HajimiLedger");
  QApplication::setOrganizationName("HajimiLab");
  QApplication::setApplicationVersion("1.0.2");
  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("哈记米本地多账号共享记账"));
  parser.addHelpOption();
  parser.addVersionOption();
  parser.addOption({"database", "SQLite database path", "path"});
  parser.process(application);
  QString path = parser.value("database");
  if (path.isEmpty()) {
    const QString directory =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(directory);
    path = directory + "/hajimi.sqlite";
  }
  try {
    hajimi::MainWindow window(path);
    window.show();
    return application.exec();
  } catch (const std::exception& error) {
    QMessageBox::critical(nullptr, QStringLiteral("无法启动"), QString::fromUtf8(error.what()));
    return 1;
  }
}
