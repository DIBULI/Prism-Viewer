#include "common/ui_text.hpp"
#include "ui/lidar_discovery_dialog.hpp"
#include <QtCore/QTimer>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTableWidget>
#include <cstdlib>
#include <iostream>

namespace {
void check(bool ok, const char* message) {
  if (!ok) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

void exercise(bool chinese) {
  prism_viewer::common::setChineseUi(chinese);
  using prism_viewer::ui::lidarDiscoveryErrorText;
  const auto down = lidarDiscoveryErrorText(
      QStringLiteral("agent error: end0 LiDAR discovery: Network is down"));
  check(down.contains("end0") && down.contains(chinese ? "网线" : "cable"),
        "physical link guidance");
  check(lidarDiscoveryErrorText(QStringLiteral("TCP Network is down")).contains("TCP"),
        "distinguish the Viewer connection from the LiDAR port");
  check(lidarDiscoveryErrorText(QStringLiteral("LiDAR discovery requires Agent 1.4.2 with Find LiDAR support"))
            .contains("1.4.2"), "unsupported Agent guidance");
  QLineEdit target;
  QLabel status;
  const auto original = QStringLiteral("192.168.1.50");
  target.setText(original);
  bool connected = true;
  prism::LidarDiscovery results;
  auto show = [&] {
    prism_viewer::ui::chooseLidarAddress(nullptr, results, target, status,
                                         [&] { return connected; });
  };
  show();
  check(target.text() == original && status.text().contains("end0") && status.text() != down, "empty result");
  results.broadcast_available = false;
  show();
  check(target.text() == original && status.text().contains(chinese ? "监听不可用" : "unavailable"),
        "busy listener");
  results.broadcast_available = true;
  results.devices = {{"192.168.1.113", "SN1", "MID-360S", 35, true},
                     {"192.168.8.172", "", "", 0, false}};
  for (int choice : {-1, 0, 1, 2}) {
    target.setText(original);
    status.clear();
    QTimer::singleShot(0, [&] {
      auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
      check(dialog && dialog->objectName() == "lidarResults", "missing result dialog");
      auto* table = dialog->findChild<QTableWidget*>("lidarDevices");
      auto* use = dialog->findChild<QPushButton*>("useLidarIp");
      check(use && table && table->rowCount() == 2 && table->columnCount() == 4, "discovery table");
      check(table->item(0, 1)->text() == "MID-360S" && table->item(0, 2)->text() == "SN1",
            "confirmed device identity");
      check(table->item(1, 3)->text() == (chinese ? "仅收到广播" : "Broadcast only"),
            "broadcast-only identity");
      table->selectRow(choice == 1 ? 1 : 0);
      check(target.text() == original, "selection changed IP before accepting");
      if (choice < 0) dialog->reject();
      else {
        if (choice == 2) connected = false;
        use->click();
      }
    });
    show();
    if (choice == 0 || choice == 1) {
      check(target.text().toStdString() == results.devices.at(choice).ip, "wrong target IP");
      check(status.text().contains(chinese ? "尚未保存" : "before saving"), "missing unsaved notice");
    } else {
      check(target.text() == original, "cancel or disconnect changed IP");
    }
  }
}
}  // namespace

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  exercise(false);
  exercise(true);
  std::cout << "PASS Find LiDAR dialog in English and Chinese\n";
}
