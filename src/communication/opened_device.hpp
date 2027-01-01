#pragma once
#include "communication/device_session.hpp"
#include "communication/native_camera_control.hpp"
#include "communication/profile_capture.hpp"

namespace prism_viewer::communication {
// Older firmware omits model identity. The product default for a valid response
// without a model is 413GSV0; an explicitly reported model is never overridden.
template<class Client, class ReadInfo>
OpenedDevice readOpenedDeviceSnapshot(Client& client, ReadInfo read_info,
    prism::DeviceModel legacy_model=prism::DeviceModel::Unknown) {
  OpenedDevice opened;
  opened.hello = client.hello();
  // Host SDK has verified this peer. Keep firmware target and runtime
  // checks separate from the versions admitted at device open.
  const auto& agent = opened.hello.version;
  if (agent != PRISM_REQUIRED_USB_SDK_VERSION && agent != "1.4.1" &&
      agent != "1.4.0" && agent != "1.3.1" && agent != "1.3.0" &&
      agent != "1.2.1" && agent != "1.2.0")
    throw std::runtime_error("Unsupported Prism Agent version: " + agent);
  try{opened.versions = client.deviceVersions();}
  catch(const std::exception& error){if(!unsupportedFeature(error))throw;opened.versions.agent=opened.hello.version;}
  const auto status = read_info(client);
  opened.device_info = status.info;
  opened.time_sync_provider = status.time_sync_provider;
  opened.serial_number = client.serialNumber();
  opened.path = client.path();
  if(legacy_model!=prism::DeviceModel::Unknown){
    if((opened.device_info.info_version!=3&&opened.device_info.info_version!=4)||
        opened.device_info.device_model!=prism::DeviceModel::Unknown||!supportsCapture(legacy_model)||
        legacy_model==prism::DeviceModel::Prism413GSV0Mono)
      throw std::runtime_error("Model selection is only available for legacy DeviceInfo v3/v4");
    opened.device_info.device_model=legacy_model;opened.legacy_model_selected=true;
  }
  if (opened.device_info.device_model == prism::DeviceModel::Unknown) {
    opened.device_info.device_model = prism::DeviceModel::Prism413GSV0;
    opened.legacy_model_selected = true;
  }
  opened.maintenance_only = !supportsCapture(opened.device_info.device_model);
  if (opened.maintenance_only) return opened;

  opened.configuration = client.deviceConfiguration();
  readProductExposure(client, opened);
  if (!usesProfileCapture(opened.device_info.device_model)){
    try{opened.gnss_timing = client.gnssTimingStatus();}
    catch(const std::exception& error){if(!unsupportedFeature(error))throw;}
  }
  try{opened.network = client.networkInfo();}
  catch(const std::exception& error){if(!unsupportedFeature(error))throw;}
  return opened;
}
} // namespace prism_viewer::communication
