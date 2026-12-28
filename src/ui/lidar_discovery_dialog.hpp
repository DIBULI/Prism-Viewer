#pragma once

#include <functional>
#include <QtCore/QString>
#include <prism/usb/lidar_discovery.hpp>

class QWidget;
class QLineEdit;
class QLabel;

namespace prism_viewer::ui {

// Leave the raw Agent message available to the diagnostic log.
QString lidarDiscoveryErrorText(const QString& detail);

// Selecting a result edits only the target field. Saving is a separate action.
void chooseLidarAddress(QWidget* parent, const prism::LidarDiscovery& result,
                        QLineEdit& target, QLabel& status,
                        const std::function<bool()>& still_connected);

}  // namespace prism_viewer::ui
