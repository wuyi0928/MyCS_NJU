#ifndef SRC_TIRE_PROGRESS_H_
#define SRC_TIRE_PROGRESS_H_

#include <QWidget>

namespace hajimi {
class TireProgress : public QWidget {
 public:
  explicit TireProgress(QWidget* parent = nullptr);
  void setRatio(double ratio);
  QSize sizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  double ratio_ = 0.0;
};
}  // namespace hajimi
#endif  // SRC_TIRE_PROGRESS_H_
