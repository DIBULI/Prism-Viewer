#include "ui/lidar_discovery_dialog.hpp"

#include "common/ui_text.hpp"
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QVBoxLayout>

namespace prism_viewer::ui {
using common::toQString;
using common::uiText;

QString lidarDiscoveryErrorText(const QString& detail) {
  if (detail.endsWith(QStringLiteral("end0 LiDAR discovery: Network is down"),
                      Qt::CaseInsensitive))
    return uiText("No Ethernet link on end0. Check the LiDAR power and cable, then search again.",
                  "雷达网口 end0 未连接。请检查雷达供电和网线后重新搜索。");
  if (detail.contains(QStringLiteral("requires Agent 1.4.2 with Find LiDAR")))
    return uiText("Install the Agent 1.4.2 build with Find LiDAR support on the device.",
                  "设备端需要安装带“搜索雷达”功能的 Agent 1.4.2。");
  return uiText("LiDAR search failed: %1", "搜索雷达失败：%1").arg(detail);
}

void chooseLidarAddress(QWidget* parent, const prism::LidarDiscovery& result,
                        QLineEdit& target, QLabel& status,
                        const std::function<bool()>& still_connected) {
  if (!still_connected()) return;
  if (result.devices.empty()) {
    status.setText(result.broadcast_available
        ? uiText("No Livox devices found. Check power, the cable and the end0 address.",
                 "未找到 Livox 雷达。请检查供电、网线和 end0 地址。")
        : uiText("Broadcast listener unavailable. No replies to active search.",
                 "状态广播监听不可用，主动搜索未收到回复。"));
    return;
  }

  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("lidarResults"));
  dialog.setWindowTitle(uiText("Find LiDAR", "搜索雷达"));
  auto* layout = new QVBoxLayout(&dialog);
  auto* hint = new QLabel(uiText(
      "Select an address to fill the target IP. Review the subnet before saving.",
      "选择雷达后只会填入目标 IP。请核对网段，再保存并应用。"), &dialog);
  hint->setWordWrap(true);
  layout->addWidget(hint);
  auto* table = new QTableWidget(static_cast<int>(result.devices.size()), 4, &dialog);
  table->setObjectName(QStringLiteral("lidarDevices"));
  table->setHorizontalHeaderLabels({uiText("IP address", "IP 地址"),
      uiText("Model", "型号"), uiText("Serial number", "序列号"), uiText("Status", "状态")});
  table->verticalHeader()->hide();
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setAlternatingRowColors(true);
  table->setShowGrid(false);
  for (int row = 0; row < table->rowCount(); ++row) {
    const auto& device = result.devices.at(row);
    const QStringList cells{toQString(device.ip),
        device.model.empty() ? QStringLiteral("—") : toQString(device.model),
        device.serial.empty() ? QStringLiteral("—") : toQString(device.serial),
        device.confirmed ? uiText("Confirmed", "已确认") : uiText("Broadcast only", "仅收到广播")};
    for (int col = 0; col < cells.size(); ++col)
      table->setItem(row, col, new QTableWidgetItem(cells.at(col)));
  }
  table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
  table->setMinimumHeight(146);
  table->selectRow(0);
  layout->addWidget(table);
  if (result.truncated)
    layout->addWidget(new QLabel(uiText("Showing the first 16 results.", "仅显示前 16 条结果。"), &dialog));
  if (!result.broadcast_available)
    layout->addWidget(new QLabel(uiText("Broadcast listener unavailable. Only active replies are shown.",
                                          "状态广播监听不可用，仅显示主动搜索结果。"), &dialog));

  auto* buttons = new QDialogButtonBox(&dialog);
  auto* fill = buttons->addButton(uiText("Use IP", "填入 IP"), QDialogButtonBox::AcceptRole);
  fill->setObjectName(QStringLiteral("useLidarIp"));
  buttons->addButton(uiText("Cancel", "取消"), QDialogButtonBox::RejectRole);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  QObject::connect(table, &QTableWidget::cellDoubleClicked, &dialog, &QDialog::accept);
  layout->addWidget(buttons);
  dialog.resize(620, result.devices.size() > 4 ? 380 : 268);
  const bool accepted = dialog.exec() == QDialog::Accepted;
  if (!still_connected()) return;
  const int row = table->currentRow();
  if (!accepted || row < 0) {
    status.setText(uiText("Search finished. Settings unchanged.", "搜索结束，设置未改变。"));
    return;
  }
  const auto& choice = result.devices.at(row);
  target.setText(toQString(choice.ip));
  status.setText(choice.confirmed
      ? uiText("Target IP filled in. Check the subnet before saving.",
               "已填入目标 IP，尚未保存。请核对网段后点击“保存并应用”。")
      : uiText("Broadcast only. Verify the device before saving and testing the connection.",
               "仅收到广播，已填入 IP，尚未保存。请核对设备后再保存并测试连接。"));
}
}  // namespace prism_viewer::ui
