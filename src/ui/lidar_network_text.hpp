#pragma once

#include "common/ui_text.hpp"
#include <prism/usb/telemetry.hpp>

namespace prism_viewer::ui {

enum class LidarNetworkOperation { Read, Save, Probe, Discover };

// A read may return a previously persisted configuration. Only a successful
// save request confirms a write during the current operation.
inline QString lidarNetworkSummary(const prism::LidarNetworkStatus& status,
                                   LidarNetworkOperation operation) {
  using common::toQString;
  using common::uiText;
  const auto host = toQString(status.configuration.host_ip);
  const auto target = toQString(status.configuration.lidar_ip);
  const auto port = toQString(status.interface_name);
  QString heading;
  if (operation == LidarNetworkOperation::Save) {
    const bool confirmed = status.persisted && status.error_code == 0 && status.error.empty();
    heading = confirmed ? uiText("Saved", "已保存")
                        : uiText("Save not confirmed", "设备未确认保存");
  } else if (status.target_reachable) {
    heading = uiText("Mid360 reachable", "Mid360 可达");
  } else if (operation == LidarNetworkOperation::Probe) {
    heading = uiText("No response from Mid360", "未收到 Mid360 的响应");
  } else {
    heading = uiText("Current settings", "当前配置");
  }
  return QStringLiteral("%1\n%2\u00a0%3 | Mid360\u00a0%4").arg(heading, port, host, target);
}

}  // namespace prism_viewer::ui
