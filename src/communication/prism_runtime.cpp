#include "communication/prism_runtime.hpp"
#include "prism/usb/network_runtime_api.hpp"
#include "prism/usb/lidar_discovery.hpp"
#include "prism/usb/profile_runtime_api.hpp"
#include "prism/usb/camera_control_runtime_api.hpp"
#include "prism/usb/exposure_group_runtime_api.hpp"
#include "prism/usb/gnss_reception_runtime_api.hpp"

#ifdef _WIN32

#include <Windows.h>

#include <filesystem>
#include <stdexcept>
#include <utility>

#ifndef PRISM_REQUIRED_USB_SDK_VERSION
#error "PRISM_REQUIRED_USB_SDK_VERSION must be provided by the Viewer build"
#endif

namespace prism_runtime {
namespace {

HMODULE loadModule() {
  static HMODULE module = [] {
    std::wstring executable_path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(
        nullptr, executable_path.data(),
        static_cast<DWORD>(executable_path.size()));
    if (length == 0 ||
        static_cast<std::size_t>(length) >= executable_path.size()) {
      throw std::runtime_error("cannot resolve Prism Viewer executable path");
    }
    executable_path.resize(length);
    const std::filesystem::path dll_path =
        std::filesystem::path(executable_path).parent_path() /
        L"prism_usb_sdk.dll";
    HMODULE module = LoadLibraryW(dll_path.c_str());
    if (module == nullptr) {
      throw std::runtime_error(
          "LoadLibraryW failed for prism_usb_sdk.dll (Windows error " +
          std::to_string(GetLastError()) + ")");
    }
    // Retain this exact module for both API tables and all client handles.
    return module;
  }();
  return module;
}

const prism::RuntimeApi* loadApi() {
  static const prism::RuntimeApi* api = [] {
    const HMODULE module = loadModule();
    const auto get_api = reinterpret_cast<prism::GetRuntimeApiFunction>(
        GetProcAddress(module, prism::kRuntimeApiEntryPoint));
    if (get_api == nullptr) {
      throw std::runtime_error(
          "prism_usb_sdk.dll does not export prism_usb_sdk_get_runtime_api");
    }
    const prism::RuntimeApi* loaded =
        get_api(prism::kRuntimeApiVersion);
    if (loaded == nullptr || loaded->abi_version != prism::kRuntimeApiVersion ||
        loaded->struct_size < sizeof(prism::RuntimeApi) ||
        loaded->sdk_version == nullptr ||
        std::string(loaded->sdk_version) != PRISM_REQUIRED_USB_SDK_VERSION ||
        loaded->msvc_version < 1900) {
      throw std::runtime_error(
          "prism_usb_sdk.dll runtime ABI/version is incompatible with this Viewer");
    }
    // Deliberately retain the module for the process lifetime. Client handles,
    // callbacks, exceptions, and returned C++ objects all use its code/CRT.
    return loaded;
  }();
  return api;
}

const prism::GnssReceptionRuntimeApi* receptionApi() {
  static const auto* api = []() -> const prism::GnssReceptionRuntimeApi* {
    const auto get_api = reinterpret_cast<prism::GetGnssReceptionRuntimeApiFunction>(
        GetProcAddress(loadModule(), prism::kGnssReceptionRuntimeApiEntryPoint));
    if (!get_api) return nullptr;
    const auto* loaded = get_api(prism::kGnssReceptionRuntimeApiVersion);
    if (!loaded || loaded->abi_version != prism::kGnssReceptionRuntimeApiVersion ||
        loaded->struct_size < sizeof(prism::GnssReceptionRuntimeApi) ||
        !loaded->gnss_reception_status) return nullptr;
    return loaded;
  }();
  return api;
}

const prism::DatasetRuntimeApi* datasetApi() {
  const auto get=reinterpret_cast<prism::GetDatasetRuntimeApiFunction>(
      GetProcAddress(loadModule(),prism::kDatasetRuntimeApiEntryPoint));
  const auto* api=get?get(prism::kDatasetRuntimeApiVersion):nullptr;
  if(!api || api->abi_version!=prism::kDatasetRuntimeApiVersion ||
      api->struct_size<sizeof(*api) || !api->list || !api->files || !api->read || !api->download)
    throw std::runtime_error("Raw dataset SDK extension unavailable; update the complete Viewer package");
  return api;
}

const prism::NetworkRuntimeApi* networkApi() {
  const auto get=reinterpret_cast<prism::GetNetworkRuntimeApiFunction>(
      GetProcAddress(loadModule(),prism::kNetworkRuntimeApiEntryPoint));
  const auto* api=get?get(prism::kNetworkRuntimeApiVersion):nullptr;
  if(!api||api->abi_version!=prism::kNetworkRuntimeApiVersion||
      api->struct_size<sizeof(*api)||!api->open||!api->is_network||!api->camera_max_fps)
    throw std::runtime_error("Network SDK extension unavailable; update the complete Viewer package");
  return api;
}

const prism::CameraControlRuntimeApi* cameraControlApi() {
  const auto get = reinterpret_cast<prism::GetCameraControlRuntimeApiFunction>(
      GetProcAddress(loadModule(), prism::kCameraControlRuntimeApiEntryPoint));
  const auto* api = get ? get(prism::kCameraControlRuntimeApiVersion) : nullptr;
  if (!prism::validCameraControlRuntimeApi(api))
    throw std::runtime_error("Matching row/gain SDK extension required; update the complete Viewer package");
  return api;
}

const prism::ProfileRuntimeApi* profileApi() {
  const auto get = reinterpret_cast<prism::GetProfileRuntimeApiFunction>(
      GetProcAddress(loadModule(), prism::kProfileRuntimeApiEntryPoint));
  const auto* api = get ? get(prism::kProfileRuntimeApiVersion) : nullptr;
  if (!api || api->abi_version != prism::kProfileRuntimeApiVersion ||
      api->struct_size < sizeof(*api) || !api->start_415rsv0 || !api->start_mixed_gpu ||
      !api->begin_live_rows || !api->finish_live_rows || !api->live_rows_pending)
    throw std::runtime_error("Matching profile SDK extension required; update the complete Viewer package");
  return api;
}

}  // namespace

prism::VideoStatus Client::startPrism415rsv0Video(uint32_t fps) { return profileApi()->start_415rsv0(handle_,fps); }
prism::VideoStatus Client::startProfileVideoGpu(uint32_t fps) { return profileApi()->start_mixed_gpu(handle_,fps); }
uint32_t Client::beginLiveExposureRows(uint8_t mask,const std::array<uint16_t,4>& rows) { return profileApi()->begin_live_rows(handle_,mask,rows); }
bool Client::finishLiveExposureRows(const prism::Frame& frame,prism::ExposureConfiguration& applied) { return profileApi()->finish_live_rows(handle_,frame,applied); }
bool Client::liveExposureRowsPending() const { return profileApi()->live_rows_pending(handle_); }
prism::CameraControlIdleStatus Client::cameraControlIdle() { return cameraControlApi()->idle(handle_); }
prism::CameraControlIdleStatus Client::stageCameraControlIdle(const prism::CameraControlIdleStatus& s,
    const std::array<prism::CameraRowGainConfig,4>& v) { return cameraControlApi()->stage_idle(handle_,s,v); }
uint32_t Client::beginCameraControlGet() { return cameraControlApi()->begin_get(handle_); }
uint32_t Client::beginCameraControlSet(const prism::CameraControlStatus& s,
    const std::array<prism::CameraRowGainConfig,4>& v) { return cameraControlApi()->begin_set(handle_,s,v); }
bool Client::finishCameraControl(const prism::Frame& f, prism::CameraControlStatus& s) { return cameraControlApi()->finish(handle_,f,s); }
bool Client::cameraControlPending() const { return cameraControlApi()->pending(handle_); }

prism::GnssReceptionStatus Client::gnssReceptionStatus() {
  const auto* api = receptionApi();
  if (!api) throw std::runtime_error("GNSS reception extension unavailable");
  return api->gnss_reception_status(handle_);
}

std::vector<prism::RecordedDataset> Client::recordedDatasets() {return datasetApi()->list(handle_);}
prism::DeviceLogArchive Client::deviceLogArchive(const prism::DeviceLogProgress& progress,const prism::DeviceLogCancel& cancel) {
  const auto get=reinterpret_cast<prism::GetDeviceLogRuntimeApi>(
      GetProcAddress(loadModule(),prism::kDeviceLogRuntimeApiEntryPoint));
  const auto* api=get?get(1):nullptr;
  if(!api||api->abi_version!=1||api->struct_size<sizeof(*api)||!api->collect)
    throw std::runtime_error("Device log SDK extension unavailable; update the complete Viewer package");
  return api->collect(handle_,progress,cancel);
}
std::string Client::downloadRecordedDataset(const std::string& name,const std::string& parent,
    const prism::DatasetProgress& progress,const prism::DatasetCancel& cancel) {
  return datasetApi()->download(handle_,name,parent,progress,cancel);
}

prism::GnssObservations Client::gnssObservations(uint64_t cursor,uint64_t session) {
  const auto get=reinterpret_cast<prism::GetGnssObservationRuntimeApi>(
      GetProcAddress(loadModule(),"prism_usb_sdk_get_gnss_observation_api"));
  const auto* api=get?get(1):nullptr;
  if(!api||api->version!=1||api->size<sizeof(*api)||!api->query)
    throw std::runtime_error("GNSS visualization SDK extension unavailable");
  return api->query(handle_,cursor,session);
}

prism::GnssRawBatch Client::gnssRaw(uint64_t cursor,uint64_t session) {
  const auto get=reinterpret_cast<prism::GetGnssRawRuntimeApi>(
      GetProcAddress(loadModule(),"prism_usb_sdk_get_gnss_raw_api"));
  const auto* api=get?get(1):nullptr;
  if(!api||api->version!=1||api->size<sizeof(*api)||!api->query)
    throw std::runtime_error("Raw GNSS SDK extension unavailable");
  return api->query(handle_,cursor,session);
}

Client::Client() : api_(loadApi()), handle_(api_->client_create()) {
  if (handle_ == nullptr) {
    throw std::runtime_error("SDK client creation failed");
  }
}
Client::~Client() {
  if (handle_ != nullptr) api_->client_destroy(handle_);
}

std::vector<prism::DeviceInfo> Client::enumerate(uint16_t vid, uint16_t pid) {
  return loadApi()->enumerate(vid, pid);
}
void Client::openDevice(const prism::DeviceInfo& d) {
  api_->open_device(handle_, d);
}
void Client::openNetworkDevice(const prism::NetworkOptions& options) {networkApi()->open(handle_,options);}
bool Client::isNetwork() const {
  // Older DLLs must retain USB support even without the optional extension.
  try{return networkApi()->is_network(handle_);}catch(...){return false;}
}
uint32_t Client::networkCameraMaxFps() const {
  return isNetwork() ? networkApi()->camera_max_fps(handle_) : 0;
}
void Client::closeDevice() { api_->close_device(handle_); }
bool Client::isOpen() const { return api_->is_open(handle_); }
std::wstring Client::path() const { return api_->path(handle_); }
std::wstring Client::serialNumber() const { return api_->serial_number(handle_); }
bool Client::keepaliveEnabled() const {
  return api_->keepalive_enabled(handle_);
}
bool Client::streamTransferActive() const noexcept {
  return api_->stream_transfer_active(handle_);
}
prism::HelloInfo Client::hello() { return api_->hello(handle_); }
prism::TimeSyncPortStatus Client::timeSyncPortStatus() {
  return api_->timesync_port_status(handle_);
}
prism::TimeSyncPortStatus Client::setTimeSyncPortMode(prism::TimeSyncPortMode mode) {
  return api_->set_timesync_port_mode(handle_, mode);
}
namespace {
const prism::RtkModuleControlRuntimeApi* rtkControlApi() {
  const auto get = reinterpret_cast<prism::GetRtkModuleControlRuntimeApiFunction>(
      GetProcAddress(loadModule(), prism::kRtkModuleControlRuntimeApiEntryPoint));
  const auto* api = get ? get(prism::kRtkModuleControlRuntimeApiVersion) : nullptr;
  if (!api || api->abi_version != prism::kRtkModuleControlRuntimeApiVersion ||
      api->struct_size < sizeof(*api) || !api->save_cors_configuration || !api->start_rtk || !api->stop_rtk)
    throw std::runtime_error("SDK does not support Timesync RTK control");
  return api;
}
}
prism::TimeSyncCorsStatus Client::saveTimeSyncCorsConfiguration(const prism::TimeSyncCorsConfiguration& configuration) {
  return rtkControlApi()->save_cors_configuration(handle_, configuration);
}
prism::TimeSyncRtkStatus Client::startRtk(const prism::RtkStartOptions& options) {
  return rtkControlApi()->start_rtk(handle_, options);
}
prism::TimeSyncRtkStatus Client::stopRtk(uint32_t timeout_ms) {
  return rtkControlApi()->stop_rtk(handle_, timeout_ms);
}
prism::TimeSyncRtkStatus Client::timeSyncRtkStatus() {
  return api_->timesync_rtk_status(handle_);
}
prism::TimeSyncRtkVersions Client::timeSyncRtkVersions() {
  return api_->timesync_rtk_versions(handle_);
}
prism::DeviceInfo Client::deviceInfo() { return api_->device_info(handle_); }
prism::DeviceVersions Client::deviceVersions() {
  return api_->device_versions(handle_);
}
prism::SystemTimeSyncResult Client::synchronizeSystemTime(
    uint32_t a, uint32_t b, uint32_t c) {
  return api_->synchronize_system_time(handle_, a, b, c);
}
prism::NetworkInfo Client::networkInfo() { return api_->network_info(handle_); }
prism::WifiHotspotStatus Client::wifiHotspotStatus() {
  return api_->wifi_hotspot_status(handle_);
}
prism::WifiHotspotStatus Client::setWifiHotspotEnabled(bool e) {
  return api_->set_wifi_hotspot_enabled(handle_, e);
}
prism::DeviceConfiguration Client::deviceConfiguration() {
  return api_->device_configuration(handle_);
}
prism::DeviceConfiguration Client::saveDeviceConfiguration(
    const prism::DeviceConfiguration& c, uint32_t m) {
  return api_->save_device_configuration(handle_, c, m);
}
prism::ExposureConfiguration Client::cameraExposure() {
  return api_->camera_exposure(handle_);
}
namespace {
const prism::ExposureGroupRuntimeApi* exposureGroupApi() {
  const auto get=reinterpret_cast<prism::GetExposureGroupRuntimeApiFunction>(GetProcAddress(loadModule(),prism::kExposureGroupRuntimeApiEntryPoint));
  const auto* api=get?get(prism::kExposureGroupRuntimeApiVersion):nullptr;
  if(!prism::validExposureGroupRuntimeApi(api))throw std::runtime_error("SDK does not support independent exposure groups");
  return api;
}
}
prism::ExposureGroupConfiguration Client::cameraExposureGroup(uint8_t group) {
  return exposureGroupApi()->get(handle_,group);
}
prism::ExposureGroupConfiguration Client::setCameraExposureGroup(const prism::ExposureGroupConfiguration& value) {
  return exposureGroupApi()->set(handle_,value);
}
prism::ExposureConfiguration Client::setExposureConfiguration(
    const prism::ExposureConfiguration& c, uint32_t m) {
  return api_->set_exposure_configuration(handle_, c, m);
}
prism::ExposureLimits Client::cameraExposureLimits() {
  return api_->camera_exposure_limits(handle_);
}
prism::ExposureLimits Client::setCameraExposureLimits(
    const prism::ExposureLimits& limits, uint32_t field_mask) {
  return api_->set_camera_exposure_limits(handle_, limits, field_mask);
}
prism::GnssTimingStatus Client::gnssTimingStatus() {
  return api_->gnss_timing_status(handle_);
}
prism::RtkCorrectionStatus Client::beginRtkCorrections() {
  return api_->begin_rtk_corrections(handle_);
}
prism::RtkCorrectionStatus Client::sendRtkCorrections(
    const uint8_t* data, size_t size, uint32_t timeout_ms) {
  return api_->send_rtk_corrections(handle_, data, size, timeout_ms);
}
prism::RtkCorrectionStatus Client::endRtkCorrections() {
  return api_->end_rtk_corrections(handle_);
}
prism::RtkCorrectionStatus Client::rtkCorrectionStatus() {
  return api_->rtk_correction_status(handle_);
}
prism::RoverRtcmStatus Client::startRoverRtcm() {
  return api_->start_rover_rtcm(handle_);
}
prism::RoverRtcmStatus Client::stopRoverRtcm() {
  return api_->stop_rover_rtcm(handle_);
}
prism::VideoStatus Client::startVideo1280x1024(uint32_t fps) {
  return api_->start_video(handle_, fps);
}
void Client::stopVideo() { api_->stop_video(handle_); }
void Client::sendVideoAck(uint32_t id) { api_->send_video_ack(handle_, id); }
prism::LidarStatus Client::lidarStatus() { return api_->lidar_status(handle_); }
namespace {
const prism::LidarPowerRuntimeApi* powerApi() {
  const auto get=reinterpret_cast<prism::GetLidarPowerRuntimeApiFunction>(
      GetProcAddress(loadModule(),prism::kLidarPowerRuntimeApiEntryPoint));
  const auto* api=get?get(prism::kLidarPowerRuntimeApiVersion):nullptr;
  if(!api || api->abi_version!=prism::kLidarPowerRuntimeApiVersion ||
      api->struct_size<sizeof(*api) || !api->query || !api->set_standby)
    throw std::runtime_error("LiDAR power SDK extension unavailable; update the complete Viewer package");
  return api;
}
}
prism::LidarPowerStatus Client::lidarPowerStatus(prism::LidarModel model,uint32_t timeout) {
  return powerApi()->query(handle_,model,timeout);
}
prism::LidarPowerStatus Client::setLidarStandby(prism::LidarModel model,bool standby,uint32_t timeout) {
  return powerApi()->set_standby(handle_,model,standby,timeout);
}
namespace {
const prism::LidarSpeedRuntimeApi* speedApi() {
  const auto get=reinterpret_cast<prism::GetLidarSpeedRuntimeApiFunction>(
      GetProcAddress(loadModule(),prism::kLidarSpeedRuntimeApiEntryPoint));
  const auto* api=get?get(prism::kLidarSpeedRuntimeApiVersion):nullptr;
  if(!api||api->abi_version!=prism::kLidarSpeedRuntimeApiVersion||api->struct_size<sizeof(*api)||!api->query||!api->set_mode)
    throw std::runtime_error("LiDAR speed SDK extension unavailable; update the complete Viewer package");
  return api;
}
}
prism::LidarSpeedStatus Client::lidarSpeedStatus(prism::LidarModel model,uint32_t timeout) {
  return speedApi()->query(handle_,model,timeout);
}
prism::LidarSpeedStatus Client::setLidarSpeedMode(prism::LidarModel model,prism::LidarSpeedMode mode,uint32_t timeout) {
  return speedApi()->set_mode(handle_,model,mode,timeout);
}
prism::LidarNetworkStatus Client::lidarNetworkStatus() {
  return api_->lidar_network_status(handle_);
}
prism::LidarNetworkStatus Client::saveLidarNetworkConfiguration(
    const prism::LidarNetworkConfiguration& configuration) {
  return api_->save_lidar_network_configuration(handle_, configuration);
}
static const prism::LidarDiscoveryRuntimeApi* discoveryApi() {
  const auto get = reinterpret_cast<prism::GetLidarDiscoveryApi>(
      GetProcAddress(loadModule(), prism::kLidarDiscoveryEntryPoint));
  const auto* api = get ? get(1) : nullptr;
  if (!api || api->abi_version != 1 || api->struct_size < sizeof(*api) || !api->discover)
    throw std::runtime_error("LiDAR discovery requires the matching Viewer SDK " PRISM_REQUIRED_USB_SDK_VERSION);
  return api;
}

prism::LidarDiscovery Client::discoverLidars() {
  return discoveryApi()->discover(handle_);
}

prism::LidarNetworkStatus Client::probeLidarNetwork() {
  return api_->probe_lidar_network(handle_);
}
prism::Frame Client::readFrame(uint32_t timeout) {
  return api_->read_frame(handle_, timeout);
}
prism::SystemUpgradeResult Client::upgradeSystem(
    const std::string& p, const prism::UpgradeOptions& o,
    const std::function<void(const prism::SystemUpgradeProgress&)>& cb) {
  return api_->upgrade_system(handle_, p, o, cb);
}

ImuStream::ImuStream(Client& c, prism::ImuSampleHandler h)
    : client_(&c), handler_(std::move(h)) {}
prism::ImuSample parseImuSample(const prism::Frame& frame) {
  return loadApi()->parse_imu_sample(frame);
}
ImuStream::~ImuStream() {
  try {
    stop();
  } catch (...) {
  }
}
void ImuStream::start(uint32_t count, uint32_t rate) {
  if (active_) return;
  if (client_ == nullptr || !client_->isOpen()) {
    throw std::runtime_error("IMU stream client is not open");
  }
  if (!handler_) throw std::runtime_error("IMU stream handler is not set");
  const prism::ImuStreamStatus status =
      client_->api_->start_imu(client_->handle_, count, rate);
  if (status.sensors != count ||
      (rate != 0 && status.nominal_rate_hz != rate)) {
    throw std::runtime_error(
        "agent acknowledged different IMU stream settings");
  }
  active_ = true;
}
void ImuStream::stop() {
  if (!active_) return;
  active_ = false;
  if (client_ != nullptr && client_->isOpen()) {
    client_->api_->stop_imu(client_->handle_);
  }
}
bool ImuStream::active() const noexcept { return active_; }
bool ImuStream::handleFrame(const prism::Frame& f) {
  if (f.type != prism::FrameType::ImuSample) return false;
  if (!active_) return true;
  handler_(client_->api_->parse_imu_sample(f));
  return true;
}

LidarStream::LidarStream(Client& c,
                         prism::LidarPointBatchHandler point_handler,
                         prism::LidarImuSampleHandler imu_handler)
    : client_(&c),
      point_handler_(std::move(point_handler)),
      imu_handler_(std::move(imu_handler)) {}
LidarStream::~LidarStream() {
  try {
    stop();
  } catch (...) {
  }
}
void LidarStream::start(prism::LidarModel m) {
  if (active_) return;
  if (client_ == nullptr || !client_->isOpen()) {
    throw std::runtime_error("LiDAR stream client is not open");
  }
  if (!point_handler_ && !imu_handler_) {
    throw std::runtime_error("LiDAR stream handlers are not set");
  }
  const prism::LidarStatus status =
      client_->api_->start_lidar(client_->handle_, m);
  if (!status.enabled || status.model != m) {
    throw std::runtime_error("agent acknowledged different LiDAR settings");
  }
  active_ = true;
}
void LidarStream::stop() {
  if (!active_) return;
  active_ = false;
  if (client_ != nullptr && client_->isOpen()) {
    client_->api_->stop_lidar(client_->handle_);
  }
}
bool LidarStream::active() const noexcept { return active_; }
bool LidarStream::handleFrame(const prism::Frame& f) {
  if (f.type == prism::FrameType::LidarPoints) {
    if (!active_) return true;
    if (point_handler_) {
      point_handler_(client_->api_->parse_lidar_point_batch(f));
    }
    return true;
  }
  if (f.type == prism::FrameType::LidarImuSample) {
    if (!active_) return true;
    if (imu_handler_) {
      imu_handler_(client_->api_->parse_lidar_imu_sample(f));
    }
    return true;
  }
  return false;
}

RoverRtcmStream::RoverRtcmStream(
    Client& c, prism::RoverRtcmHandler handler)
    : client_(&c), handler_(std::move(handler)) {}
RoverRtcmStream::~RoverRtcmStream() {
  try {
    stop();
  } catch (...) {
  }
}
void RoverRtcmStream::start() {
  if (active_) return;
  if (client_ == nullptr || !client_->isOpen() || !handler_) {
    throw std::runtime_error("rover RTCM stream is not ready");
  }
  const prism::RoverRtcmStatus status = client_->startRoverRtcm();
  if (!status.enabled) {
    throw std::runtime_error("agent did not enable rover RTCM stream");
  }
  active_ = true;
}
void RoverRtcmStream::stop() {
  if (!active_) return;
  active_ = false;
  if (client_ != nullptr && client_->isOpen()) {
    const prism::RoverRtcmStatus status = client_->stopRoverRtcm();
    if (status.enabled) {
      throw std::runtime_error("agent did not stop rover RTCM stream");
    }
  }
}
bool RoverRtcmStream::active() const noexcept { return active_; }
bool RoverRtcmStream::handleFrame(const prism::Frame& f) {
  if (f.type != prism::FrameType::RoverRtcm) return false;
  if (active_) handler_(client_->api_->parse_rover_rtcm_chunk_view(f));
  return true;
}

prism::SystemUpgradePackageInfo inspectSystemUpgradePackage(
    const std::string& p) {
  return loadApi()->inspect_system_upgrade_package(p);
}
prism::HeartbeatStatus parseHeartbeat(const prism::Frame& f) {
  return loadApi()->parse_heartbeat(f);
}
prism::VideoChunkView parseVideoChunkView(const prism::Frame& f) {
  return loadApi()->parse_video_chunk_view(f);
}
prism::VideoMeta parseVideoMeta(const prism::Frame& f) {
  return loadApi()->parse_video_meta(f);
}
const char* usbLinkSpeedName(prism::UsbLinkSpeed s) {
  return loadApi()->usb_link_speed_name(s);
}
const char* sensorBoardErrorCodeName(prism::SensorBoardErrorCode c) {
  return loadApi()->sensor_board_error_code_name(c);
}

}  // namespace prism_runtime

#endif

#ifndef _WIN32
extern "C" const prism::RuntimeApi* prism_usb_sdk_get_runtime_api(uint32_t);
extern "C" const prism::LidarDiscoveryRuntimeApi* prism_usb_sdk_get_lidar_discovery_api(uint32_t);
#endif

namespace prism_runtime {
std::string checkedSdkVersion() {
#ifdef _WIN32
  const auto* api = loadApi();
  discoveryApi();
#else
  const auto* api = prism_usb_sdk_get_runtime_api(prism::kRuntimeApiVersion);
  if (!api || api->abi_version != prism::kRuntimeApiVersion ||
      api->struct_size != sizeof(*api) || !api->sdk_version ||
      std::string(api->sdk_version) != PRISM_REQUIRED_USB_SDK_VERSION)
    throw std::runtime_error("Viewer requires Prism SDK " PRISM_REQUIRED_USB_SDK_VERSION);
  const auto* discovery = prism_usb_sdk_get_lidar_discovery_api(1);
  if (!discovery || discovery->abi_version != 1 ||
      discovery->struct_size < sizeof(*discovery) || !discovery->discover)
    throw std::runtime_error("Viewer SDK is missing Find LiDAR support");
#endif
  return api->sdk_version;
}
}  // namespace prism_runtime
