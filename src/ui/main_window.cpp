#include "communication/device_info_compat.hpp"
#include "prism/usb/lidar_points.hpp"
#include "communication/prism_runtime.hpp"
#include "communication/profile_capture.hpp"
#include "communication/native_camera_control.hpp"
#include "communication/rtk_corrections.hpp"
#include "common/ui_text.hpp"
#include "communication/device_session.hpp"
#include "control/operation_controller.hpp"
#include "cors/cors_session.hpp"
#include "dataset/dataset_browser.hpp"
#include "dataset/gnss_dataset.hpp"
#include "dataset/dataset_playback.hpp"
#include "dataset/dataset_playback_timing.hpp"
#include "dataset/rosbag_exporter.hpp"
#include "dataset/image_sequence_exporter.hpp"
#include "dataset/common_exporter.hpp"
#include <QtCore/QEventLoop>
#include <future>
#include "dataset/recording_startup_gate.hpp"
#include "dataset/recording_usb_gate.hpp"
#include "imu_units.hpp"
#include "imu_timestamp_policy.hpp"
#include "transfer/camera_frame_assembler.hpp"
#include "ui/app_theme.hpp"
#include "ui/camera_encoding_panel.hpp"
#include "ui/camera_exposure_panel.hpp"
#include "ui/mixed_exposure_panel.hpp"
#include "ui/native_camera_control_panel.hpp"
#include "ui/camera_zoom_dialog.hpp"
#include "ui/zoomable_image_view.hpp"
#include "ui/cors_panel.hpp"
#include "ui/gnss_visualization.hpp"
#include "ui/device_info_panel.hpp"
#include "ui/time_source_text.hpp"
#include "ui/image_view_label.hpp"
#include "ui/independent_preview_mailbox.hpp"
#include "common/raw8_codec.hpp"
#include "ui/raw_preview_group.hpp"
#include "ui/camera_lane_progress.hpp"
#include "ui/imu_sample_rate.hpp"
#include "ui/lidar_point_cloud_widget.hpp"
#include "ui/lidar_rotation_controls.hpp"
#include "ui/lidar_power_panel.hpp"
#include "ui/lidar_discovery_dialog.hpp"
#include "ui/lidar_network_text.hpp"
#include "ui/main_window.hpp"
#include "ui/viewer_update_dialog.hpp"
#include "update/startup_ack.hpp"
#include "update/cleanup.hpp"
#include "ui/preview_image_decoder.hpp"
#include "ui/raw_preview.hpp"
#include "communication/capture_credits.hpp"
#include "ui/recording_loss_warning.hpp"
#include "ui/rk_dataset_dialog.hpp"
#include "ui/device_logs_dialog.hpp"
#include "ui/wifi_hotspot_panel.hpp"

#include <QtCore/QByteArray>
#include <QtCore/QBuffer>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QStandardPaths>
#include <QtCore/QEvent>
#include <QtCore/QFileInfo>
#include <QtCore/QMetaObject>
#include <QtCore/QLocale>
#include <QtCore/QProcess>
#include <QtCore/QSaveFile>
#include <QtCore/QSettings>
#include <QtCore/QSignalBlocker>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QTemporaryDir>
#include <QtNetwork/QSslSocket>
#include "ui/imu_trace_view.hpp"
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QtGui/QAction>
#else
#include <QtWidgets/QAction>
#endif
#include <QtGui/QBrush>
#include <QtGui/QCloseEvent>
#include <QtGui/QClipboard>
#include <QtGui/QColor>
#include <QtGui/QImage>
#include <QtGui/QIcon>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPixmap>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QApplication>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtCore/QRegularExpression>
#include <QtNetwork/QHostAddress>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QProgressDialog>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSlider>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>


#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <locale>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include "dataset/raw8_dataset.hpp"
#include "dataset/raw8_recorder.hpp"
#include <numeric>
#include "ui/raw_dataset_decoder.hpp"
#include "ui/lidar_playback_decoder.hpp"

namespace {

constexpr auto kImuRateWindow = std::chrono::seconds(5);
constexpr auto kCameraRateWindow = std::chrono::seconds(2);
constexpr auto kCameraFrameSetProgressTimeout = std::chrono::seconds(5);
constexpr auto kCameraControlCommandFreshnessLimit =
    std::chrono::seconds(1);
// Keep transport processing at the native IMU rate. The table receives the
// latest value at 50 Hz, while the chart keeps a separate bounded 100 Hz
// sample stream and repaints at about 30 fps. This preserves short motion
// details without making the plot redraw at the 500/1000 Hz sensor rate.
constexpr auto kImuUiPeriod = std::chrono::milliseconds(20);
constexpr auto kImuUiFlushPeriod = std::chrono::milliseconds(20);
constexpr auto kImuPlotSamplePeriod = std::chrono::milliseconds(10);
constexpr auto kImuPlotRefreshPeriod = std::chrono::milliseconds(33);
constexpr size_t kMaximumPendingImuPlotSamples = 32;
constexpr auto kMetadataUiPeriod = std::chrono::milliseconds(200);
constexpr auto kCameraStatusUiPeriod = std::chrono::milliseconds(250);
constexpr size_t kMaximumQueuedPreviewFrameSets = 1;
constexpr int kCameraPreviewWidth = 640;
constexpr int kCameraPreviewHeight = 512;
// Keep the top-level minimum below a common 1600x900 desktop. Individual tab
// pages may contain larger controls, but hidden pages must not prevent the
// window manager from honoring maximize on the active screen.
constexpr int kMaximumMainWindowMinimumWidth = 1600;
constexpr int kMaximumMainWindowMinimumHeight = 900;
using prism_viewer::common::fromFilesystemPath;
using prism_viewer::common::toFilesystemPath;
using prism_viewer::common::toQString;
using prism_viewer::common::uiText;
using prism_viewer::common::wideToQString;
using prism_viewer::dataset::DatasetImageEntry;
using prism_viewer::dataset::DatasetPlaybackData;
using prism_viewer::dataset::DatasetPlaybackEvent;
using prism_viewer::dataset::DatasetPlaybackEventType;
using prism_viewer::dataset::DatasetPlaybackImuSample;
using prism_viewer::dataset::DatasetPlaybackLidarBatch;
using prism_viewer::dataset::DatasetPlaybackLidarImuSample;
using prism_viewer::dataset::DatasetTimestampSummary;
using prism_viewer::dataset::DatasetValidationResult;
using prism_viewer::dataset::DatasetValidationSeverity;
using prism_viewer::dataset::ImageSequenceFormat;
using prism_viewer::dataset::RosbagFormat;
using prism_viewer::dataset::sanitizeDatasetPlaybackRate;
using prism_viewer::dataset::validatePrismDataset;
using prism_viewer::dataset::TumFileSummary;
using prism_viewer::dataset::inspectDatasetCameraIndexes;
using prism_viewer::dataset::firstDatasetPlaybackEventAfter;
using prism_viewer::dataset::loadDatasetLidarPoints;
using prism_viewer::communication::TimeSyncProvider;
using prism_viewer::communication::readDeviceInfo;
using prism_viewer::communication::timeSyncProviderName;
using prism_viewer::dataset::loadDatasetPlaybackData;
using prism_viewer::dataset::loadDatasetImage;
using prism_viewer::dataset::loadDatasetImageIndex;
using prism_viewer::dataset::summarizeTumFile;
using prism_viewer::imu_units::AccelerationUnit;
using prism_viewer::imu_units::AngularVelocityUnit;
using prism_viewer::imu_units::TemperatureUnit;
using prism_viewer::imu_units::convertAcceleration;
using prism_viewer::imu_units::convertAngularVelocity;
using prism_viewer::imu_units::convertTemperature;
using prism_viewer::ui::CameraEncodingPanel;
using prism_viewer::ui::CameraExposurePanel;
using prism_viewer::ui::CameraZoomDialog;
using prism_viewer::ui::CorsPanel;
using prism_viewer::ui::DeviceInfoPanel;
using prism_viewer::ui::WifiHotspotPanel;
using prism_viewer::ui::WifiHotspotViewState;
using prism_viewer::ui::decodePreviewJpeg;

QString accelerationUnitText(AccelerationUnit unit) {
  switch (unit) {
    case AccelerationUnit::MilliGravity:
      return QStringLiteral("mg");
    case AccelerationUnit::Gravity:
      return QStringLiteral("g");
    case AccelerationUnit::MetresPerSecondSquared:
      return QStringLiteral("m/s") + QChar(0x00b2);
  }
  return QStringLiteral("g");
}

QString angularVelocityUnitText(AngularVelocityUnit unit) {
  switch (unit) {
    case AngularVelocityUnit::MilliDegreesPerSecond:
      return QStringLiteral("mdps");
    case AngularVelocityUnit::DegreesPerSecond:
      return QChar(0x00b0) + QStringLiteral("/s");
    case AngularVelocityUnit::RadiansPerSecond:
      return QStringLiteral("rad/s");
  }
  return QChar(0x00b0) + QStringLiteral("/s");
}

QString temperatureUnitText(TemperatureUnit unit) {
  switch (unit) {
    case TemperatureUnit::MilliCelsius:
      return QStringLiteral("m") + QChar(0x00b0) + QStringLiteral("C");
    case TemperatureUnit::Celsius:
      return QChar(0x00b0) + QStringLiteral("C");
  }
  return QChar(0x00b0) + QStringLiteral("C");
}

QString unitTokenText(AccelerationUnit unit) {
  const std::string_view value = prism_viewer::imu_units::token(unit);
  return QString::fromLatin1(value.data(), static_cast<int>(value.size()));
}

QString unitTokenText(AngularVelocityUnit unit) {
  const std::string_view value = prism_viewer::imu_units::token(unit);
  return QString::fromLatin1(value.data(), static_cast<int>(value.size()));
}

QString unitTokenText(TemperatureUnit unit) {
  const std::string_view value = prism_viewer::imu_units::token(unit);
  return QString::fromLatin1(value.data(), static_cast<int>(value.size()));
}

int accelerationDisplayPrecision(AccelerationUnit unit) {
  return unit == AccelerationUnit::MilliGravity ? 0 : 4;
}

int angularVelocityDisplayPrecision(AngularVelocityUnit unit) {
  switch (unit) {
    case AngularVelocityUnit::MilliDegreesPerSecond:
      return 0;
    case AngularVelocityUnit::DegreesPerSecond:
      return 3;
    case AngularVelocityUnit::RadiansPerSecond:
      return 5;
  }
  return 3;
}

int temperatureDisplayPrecision(TemperatureUnit unit) {
  return unit == TemperatureUnit::MilliCelsius ? 0 : 2;
}

int32_t roundedInt32(double value) {
  const double bounded = std::clamp(
      value, static_cast<double>(std::numeric_limits<int32_t>::min()),
      static_cast<double>(std::numeric_limits<int32_t>::max()));
  return static_cast<int32_t>(std::llround(bounded));
}

// Opt-in stage diagnostics distinguish transport reception from lossy preview
// scheduling. No pixels, credentials or persistent device settings are logged.
void traceProfilePreview(const char* stage, uint64_t generation, unsigned camera,
                         uint32_t frame_id, uint64_t sequence,
                         int64_t duration_us = 0, uint32_t source_id = 0) {
  static const bool enabled = qEnvironmentVariableIsSet("PRISM_PROFILE_TRACE");
  if (!enabled) return;
  static std::mutex trace_mutex;
  std::lock_guard<std::mutex> lock(trace_mutex);
  const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  std::cerr << "PROFILE_STAGE stage=" << stage << " gen=" << generation
            << " cam=" << camera << " frame=" << frame_id << " seq=" << sequence
            << " us=" << now << " duration_us=" << duration_us
            << " source=" << source_id << '\n';
}

struct CameraPreviewJob {
  std::optional<prism_viewer::ui::PreviewGroupKey> group_key;
  uint64_t group_token = 0;
  uint8_t raw_group_mask = 0x0f;
  std::array<uint8_t,4> formats{};
  std::array<QString,4> stats{};
  bool independent_image=false;
  uint32_t frame_id = 0;
  uint64_t received_frame_sets = 0;
  uint64_t generation = 0;
  QSize maximum_preview_size{kCameraPreviewWidth, kCameraPreviewHeight};
  std::array<std::vector<uint8_t>, 4> jpeg;

  bool isB8G2() const {
    return independent_image &&
           std::find(formats.begin(), formats.end(), prism::capture::kRaw8B8G2) != formats.end();
  }
};

struct DecodedCameraPreviewJob {
  std::optional<prism_viewer::ui::PreviewGroupKey> group_key;
  uint64_t group_token = 0;
  std::array<QString,4> stats{};
  std::array<std::optional<prism_viewer::ProfileFrameMetadata>,4> metadata{};
  std::array<bool,4> is_raw{};
  bool independent_image = false;
  uint32_t frame_id = 0;
  uint64_t received_frame_sets = 0;
  uint64_t generation = 0;
  bool decode_ok = true;
  size_t failed_camera = 0;
  std::array<QImage, 4> images;
  std::array<bool, 4> full_resolution{};
};

struct ImuUiSnapshot {
  prism::ImuSample sample;
  uint64_t received_count = 0;
  double sample_rate_hz = 0.0;
  double receive_rate_hz = 0.0;
  uint64_t sequence_faults = 0;
  uint64_t clock_faults = 0;
  uint64_t interval_min_us = 0;
  uint64_t interval_max_us = 0;
  bool rate_pps_anchored = false;
  uint64_t fsync_event_count = 0;
  uint64_t last_fsync_sample_us = 0;
  bool last_fsync_delay_valid = false;
};

struct PendingImuPlotSample {
  prism::ImuSample sample;
  std::chrono::steady_clock::time_point received_at;
};

class SampleRateTracker {
 public:
  void add(std::chrono::steady_clock::time_point now) {
    ++total_samples_;
    if (anchors_.empty()) {
      anchors_.push_back({now, total_samples_});
      next_anchor_ = now + kAnchorPeriod;
      return;
    }
    if (now < next_anchor_) return;

    anchors_.push_back({now, total_samples_});
    next_anchor_ = now + kAnchorPeriod;
    while (anchors_.size() > 2 &&
           now - anchors_[1].time >= kImuRateWindow) {
      anchors_.pop_front();
    }
  }

  double rate(std::chrono::steady_clock::time_point now) const {
    if (anchors_.empty()) return 0.0;
    const double elapsed =
        std::chrono::duration<double>(now - anchors_.front().time).count();
    if (elapsed <= 0.0) return 0.0;
    return static_cast<double>(total_samples_ - anchors_.front().sample_count) /
           elapsed;
  }

 private:
  struct Anchor {
    std::chrono::steady_clock::time_point time;
    uint64_t sample_count = 0;
  };

  static constexpr auto kAnchorPeriod = std::chrono::milliseconds(100);
  std::deque<Anchor> anchors_;
  std::chrono::steady_clock::time_point next_anchor_{};
  uint64_t total_samples_ = 0;
};

using prism_viewer::ui::ImageViewLabel;
using prism_viewer::ui::LidarNetworkOperation;

enum class DatasetRecordingMode {
  Full,
  ImuOnly,
};

enum class DatasetTimestampDomain {
  SensorBoardBoot,
  UnixUtc,
};

DatasetTimestampDomain datasetTimestampDomainForProvider(
    TimeSyncProvider provider) {
  switch (provider) {
    case TimeSyncProvider::SensorBoardInternal:
      return DatasetTimestampDomain::SensorBoardBoot;
    case TimeSyncProvider::RkPtp:
    case TimeSyncProvider::Gps:
    case TimeSyncProvider::LegacyUnknown:
      return DatasetTimestampDomain::UnixUtc;
  }
  return DatasetTimestampDomain::SensorBoardBoot;
}

bool shouldTakeFrameJob(bool frame_available, bool lidar_available,
                        uint64_t frame_timestamp_us,
                        uint64_t lidar_timestamp_us) {
  return frame_available &&
         (!lidar_available || frame_timestamp_us <= lidar_timestamp_us);
}

struct DatasetRecordingSummary {
  DatasetRecordingMode mode = DatasetRecordingMode::Full;
  bool had_session = false;
  bool success = true;
  std::array<uint64_t, 2> sample_count{};
  std::array<uint64_t, 4> image_count{};
  uint64_t dropped_frame_sets = 0;
  prism_viewer::ui::RecordingCameraLoss camera_loss;
  uint64_t lidar_batch_count = 0;
  uint64_t lidar_point_count = 0;
  uint64_t dropped_lidar_batches = 0;
  uint64_t dropped_lidar_points = 0;
  uint64_t lidar_imu_sample_count = 0;
  uint64_t rover_rtcm_batch_count = 0;
  uint64_t rover_rtcm_byte_count = 0;
  uint64_t rover_rtcm_agent_dropped_bytes = 0;
  uint64_t base_rtcm_batch_count = 0;
  uint64_t base_rtcm_byte_count = 0;
  uint64_t time_sync_sample_count = 0;
  uint64_t time_sync_transition_count = 0;
  std::array<uint64_t, 2> unsynced_imu_samples_dropped{};
  uint64_t unsynced_camera_frame_sets_dropped = 0;
  uint64_t unsynced_lidar_batches_dropped = 0;
  uint64_t unsynced_lidar_points_dropped = 0;
  uint64_t unsynced_lidar_imu_samples_dropped = 0;
  std::string error;

  uint64_t unsyncedDropCount() const {
    return unsynced_imu_samples_dropped[0] +
           unsynced_imu_samples_dropped[1] +
           unsynced_camera_frame_sets_dropped +
           unsynced_lidar_batches_dropped +
           unsynced_lidar_imu_samples_dropped;
  }
};

// Records either a complete dataset or IMU-only data. imu0/imu1 always mean
// the two onboard sensors; an enabled Livox IMU is written independently as
// lidar_imu.tum. In full mode, image and point-cloud payloads are appended to
// sequential containers so exFAT does not allocate a 256-KiB cluster for every
// message. The large-payload writer stays off the USB receive thread.
class DatasetRecorder {
 public:
  struct ReceivedStreamsPolicy {
    bool enabled=false;
    bool raw8_companion=false; // RAW and onboard IMU share this root via Raw8Recorder.
    std::string device_model="413GSV0";
    std::string device_serial;
  };
  // Optional limits/latency hook are used by the deterministic disk-pressure
  // self-test. Production retains the 256-job / 128 MiB bounds.
  explicit DatasetRecorder(size_t queue_frames=256, uint64_t queue_bytes=128ull*1024*1024,
                           std::function<void()> before_write={})
      : queue_frames_(queue_frames),queue_bytes_(queue_bytes),before_write_(std::move(before_write)) {}
  bool start(const std::filesystem::path& root, bool overwrite,
             DatasetRecordingMode mode, bool record_lidar_streams,
             DatasetTimestampDomain timestamp_domain, std::string* error,
             unsigned required_imu_mask = 3, bool lidar_has_imu = true,
             const ReceivedStreamsPolicy* received_policy = nullptr) {
    std::unique_lock<std::mutex> lock(mutex_);
    try {
      if (session_open_) {
        if (error != nullptr) *error = "a dataset recording is already active";
        return false;
      }
      received_policy_=received_policy?*received_policy:ReceivedStreamsPolicy{};
      if(received_policy_.raw8_companion&&(!received_policy_.enabled||overwrite)){
        if(error)*error="RAW companion must use a new, non-overwriting received-streams session";return false;
      }
      if(received_policy_.device_model.find_first_of("\r\n=")!=std::string::npos){
        if(error)*error="Invalid dataset model name";return false;
      }
      if(received_policy_.device_serial.find_first_of("\r\n")!=std::string::npos||
          received_policy_.device_serial.find('\0')!=std::string::npos){
        if(error)*error="Invalid dataset device serial";return false;
      }
      if(received_policy_.device_model=="21312V0"&&received_policy_.device_serial.empty()){
        if(error)*error="Device serial unavailable for recording";return false;
      }
      if(received_policy_.enabled){record_lidar_streams=true;lidar_has_imu=true;}

      std::error_code filesystem_error;
      std::filesystem::create_directories(root, filesystem_error);
      if (filesystem_error) {
        if (error != nullptr) *error = "cannot create the dataset directory";
        return false;
      }
      root_ = root;
      const std::array<std::filesystem::path, 27> known_outputs = {
          root_ / "imu0.tum", root_ / "imu1.tum", root_ / "cam0.tum",
          root_ / "cam1.tum", root_ / "cam2.tum", root_ / "cam3.tum",
          root_ / "lidar.tum", root_ / "lidar_imu.tum",
          root_ / "gps_rtk.csv",
          root_ / "rover_rtcm.bin", root_ / "rover_rtcm.csv",
          root_ / "base_rtcm.bin", root_ / "base_rtcm.csv",
          root_ / "time_sync.csv", root_ / "dataset.info",
          root_ / "imu_metadata.csv", root_ / "gnss_observations.bin",
          root_ / "gnss_observations.csv", root_ / "gnss_receiver.csv",
          root_ / "gnss_receiver_rtk.csv", root_ / "gnss_quality.csv",
          root_ / "gnss_status.csv", root_ / "gnss_raw.bin", root_ / "gnss_raw.csv",
          root_ / "cors_rtcm.bin", root_ / "cors_rtcm.csv", root_ / "gnss_raw_status.csv"};
      bool existing_dataset = false;
      for (const auto& path : known_outputs) {
        if(received_policy_.raw8_companion&&(path.filename()=="dataset.info"||
             path.filename()=="imu_metadata.csv"||path.filename()=="imu0.tum"||path.filename()=="imu1.tum"))continue;
        const bool exists = std::filesystem::exists(path, filesystem_error);
        if (filesystem_error) {
          if (error != nullptr) {
            *error = "cannot inspect the dataset directory";
          }
          return false;
        }
        existing_dataset = existing_dataset || exists;
      }
      if(received_policy_.raw8_companion&&std::filesystem::exists(root_/"streams.info")){
        if(error)*error="Companion dataset already exists";return false;
      }
      for (size_t camera = 0; camera < 4; ++camera) {
        const bool exists = std::filesystem::exists(
            root_ / ("cam" + std::to_string(camera)), filesystem_error);
        if (filesystem_error) {
          if (error != nullptr) {
            *error = "cannot inspect the dataset directory";
          }
          return false;
        }
        existing_dataset = existing_dataset || exists;
      }
      std::vector<std::filesystem::path> old_data_containers;
      std::filesystem::directory_iterator iterator(root_, filesystem_error);
      const std::filesystem::directory_iterator end;
      if (filesystem_error) {
        if (error != nullptr) {
          *error = "cannot inspect the dataset directory";
        }
        return false;
      }
      while (iterator != end) {
        if (isDatasetDataContainer(iterator->path())) {
          existing_dataset = true;
          old_data_containers.push_back(iterator->path());
        }
        iterator.increment(filesystem_error);
        if (filesystem_error) {
          if (error != nullptr) {
            *error = "cannot inspect all entries in the dataset directory";
          }
          return false;
        }
      }
      if (existing_dataset && !overwrite) {
        if (error != nullptr) *error = "dataset files already exist";
        return false;
      }
      if (overwrite) {
        for (const auto& path : known_outputs) {
          std::filesystem::remove(path, filesystem_error);
          if (filesystem_error) {
            if (error != nullptr) {
              *error = "cannot replace an old dataset index";
            }
            return false;
          }
        }
        for (size_t camera = 0; camera < 4; ++camera) {
          std::filesystem::remove_all(
              root_ / ("cam" + std::to_string(camera)), filesystem_error);
          if (filesystem_error) {
            if (error != nullptr) {
              *error = "cannot replace an old camera directory";
            }
            return false;
          }
        }
        for (const auto& path : old_data_containers) {
          std::filesystem::remove(path, filesystem_error);
          if (filesystem_error) {
            if (error != nullptr) {
              *error = "cannot replace an old dataset data container";
            }
            return false;
          }
        }
      }

      imu_counts_.fill(0);
      image_counts_.fill(0);
      dropped_frame_sets_ = 0;
      queue_dropped_images_.fill(0);
      queue_received_images_.fill(0);
      queue_dropped_sets_ = 0;
      partial_frame_sets_ = 0;
      lidar_batch_count_ = 0;
      lidar_point_count_ = 0;
      dropped_lidar_batches_ = 0;
      dropped_lidar_points_ = 0;
      lidar_imu_sample_count_ = 0;
      rover_rtcm_batch_count_ = 0;
      rover_rtcm_byte_count_ = 0;
      rover_rtcm_agent_dropped_bytes_ = 0;
      base_rtcm_batch_count_ = 0;
      base_rtcm_byte_count_ = 0;
      time_sync_sample_count_ = 0;
      time_sync_transition_count_ = 0;
      have_last_time_sync_provider_ = false;
      last_time_sync_provider_ = TimeSyncProvider::Unsynced;
      unsynced_imu_samples_dropped_.fill(0);
      unsynced_camera_frame_sets_dropped_ = 0;
      unsynced_lidar_batches_dropped_ = 0;
      unsynced_lidar_points_dropped_ = 0;
      unsynced_lidar_imu_samples_dropped_ = 0;
      write_failed_ = false;
      write_error_.clear();
      frame_jobs_.clear();
      lidar_jobs_.clear();
      queued_payload_bytes_ = 0;
      stop_writer_ = false;
      start_unix_us_ = wallClockUs();
      start_steady_time_ = std::chrono::steady_clock::now();
      gnss_stats_ = {};
      gnss_writer_ = std::make_unique<prism_gnss_dataset::BufferedWriter>(root_);
      startup_gate_ = StartupGate(required_imu_mask?required_imu_mask:3);
      received_imu_sequence_.fill(0);received_imu_stamp_.fill(0);
      lidar_has_imu_ = lidar_has_imu;
      startup_imu_.fill(0);
      startup_camera_ = startup_lidar_ = startup_lidar_imu_ = 0;
      rejected_imu_ = 0;
      camera_chunk_index_ = 0;
      camera_chunk_size_ = 0;
      camera_chunk_name_.clear();
      lidar_chunk_index_ = 0;
      lidar_chunk_size_ = 0;
      lidar_chunk_name_.clear();
      mode_.store(mode, std::memory_order_relaxed);
      record_lidar_streams_.store(record_lidar_streams,
                                  std::memory_order_relaxed);
      timestamp_domain_ = timestamp_domain;

      // Buffers outlive their streams, including close/reopen at a chunk boundary.
      camera_buffer_.resize(4u * 1024u * 1024u);
      lidar_buffer_.resize(4u * 1024u * 1024u);
      camera_chunk_file_.rdbuf()->pubsetbuf(camera_buffer_.data(), camera_buffer_.size());
      lidar_chunk_file_.rdbuf()->pubsetbuf(lidar_buffer_.data(), lidar_buffer_.size());
      if(!received_policy_.raw8_companion){
      imu_metadata_file_.open(root_ / "imu_metadata.csv", std::ios::out | std::ios::trunc);
      imu_metadata_file_.imbue(std::locale::classic());
      if (!imu_metadata_file_.is_open()) {
        closeFiles();
        if (error) *error = "cannot open IMU diagnostics";
        return false;
      }
      imu_metadata_file_ << "phase,sensor_id,timestamp_us,sample_id,timestamp_synced,sample_gap,recording_elapsed_us,ax_mg,ay_mg,az_mg,gx_mdps,gy_mdps,gz_mdps,format,flags,fsync_event,fsync_delay_valid,temp_milli_c\n";

      for (size_t sensor = 0; sensor < imu_files_.size(); ++sensor) {
        imu_files_[sensor].open(
            root_ / ("imu" + std::to_string(sensor) + ".tum"),
            std::ios::out | std::ios::trunc);
        imu_files_[sensor].imbue(std::locale::classic());
        if (!imu_files_[sensor].is_open()) {
          closeFiles();
          if (error != nullptr) {
            *error = "cannot open output file for IMU" +
                     std::to_string(sensor);
          }
          return false;
        }
        imu_files_[sensor]
            << "# Prism TUM-style IMU stream\n"
            << "# timestamp[s] ax[m/s^2] ay[m/s^2] az[m/s^2] "
               "gx[rad/s] gy[rad/s] gz[rad/s]\n";
      }
      }
      if (mode == DatasetRecordingMode::Full) {
        for (size_t camera = 0; camera < camera_index_files_.size(); ++camera) {
          camera_index_files_[camera].open(
              root_ / ("cam" + std::to_string(camera) + ".tum"),
              std::ios::out | std::ios::trunc);
          camera_index_files_[camera].imbue(std::locale::classic());
          if (!camera_index_files_[camera].is_open()) {
            closeFiles();
            if (error != nullptr) *error = "cannot open camera index file";
            return false;
          }
          camera_index_files_[camera]
              << "# Prism TUM-style image stream\n"
              << "# timestamp[s] container_path byte_offset byte_size "
                 "actual_exposure_us\n";
        }
        if (record_lidar_streams) {
          lidar_index_file_.open(root_ / "lidar.tum",
                                 std::ios::out | std::ios::trunc);
          lidar_index_file_.imbue(std::locale::classic());
          if (!lidar_index_file_.is_open()) {
            closeFiles();
            if (error != nullptr) *error = "cannot open LiDAR index file";
            return false;
          }
          lidar_index_file_
              << "# Prism LiDAR point-batch stream\n"
              << "# timestamp[s] container_path byte_offset byte_size "
                 "point_count model device_type time_type batch_id "
                 "timestamp_raw time_interval_100ns timestamp_synced "
                 "tai_offset_applied\n";
        }
      }
      if (record_lidar_streams && lidar_has_imu_) {
        lidar_imu_file_.open(root_ / "lidar_imu.tum",
                             std::ios::out | std::ios::trunc);
        lidar_imu_file_.imbue(std::locale::classic());
        if (!lidar_imu_file_.is_open()) {
          closeFiles();
          if (error != nullptr) *error = "cannot open LiDAR IMU output file";
          return false;
        }
        lidar_imu_file_
            << "# Prism Livox IMU stream (separate from onboard imu0/imu1)\n"
            << "# timestamp[s] ax[m/s^2] ay[m/s^2] az[m/s^2] "
               "gx[rad/s] gy[rad/s] gz[rad/s] model device_type "
               "time_type sample_id timestamp_raw timestamp_synced "
               "tai_offset_applied\n";
      }

      time_sync_file_.open(root_ / "time_sync.csv",
                           std::ios::out | std::ios::trunc);
      time_sync_file_.imbue(std::locale::classic());
      if (!time_sync_file_.is_open()) {
        closeFiles();
        if (error != nullptr) {
          *error = "cannot open time-sync status output file";
        }
        return false;
      }
      time_sync_file_
          << "# Prism time-synchronization status snapshots\n"
          << "sample_index,recording_elapsed_us,host_receive_unix_us,"
             "rk_system_time_us,device_info_version,sensor_board_online,"
             "sensor_board_time_synced,time_sync_provider,"
             "time_sync_provider_name,imu_time_synced_mask,"
             "sensor_board_error_flags\n";

      rover_rtcm_data_file_.open(
          root_ / "rover_rtcm.bin",
          std::ios::out | std::ios::binary | std::ios::trunc);
      rover_rtcm_index_file_.open(
          root_ / "rover_rtcm.csv", std::ios::out | std::ios::trunc);
      base_rtcm_data_file_.open(
          root_ / "base_rtcm.bin",
          std::ios::out | std::ios::binary | std::ios::trunc);
      base_rtcm_index_file_.open(
          root_ / "base_rtcm.csv", std::ios::out | std::ios::trunc);
      rover_rtcm_index_file_.imbue(std::locale::classic());
      base_rtcm_index_file_.imbue(std::locale::classic());
      if (!rover_rtcm_data_file_.is_open() ||
          !rover_rtcm_index_file_.is_open() ||
          !base_rtcm_data_file_.is_open() ||
          !base_rtcm_index_file_.is_open()) {
        closeFiles();
        if (error != nullptr) *error = "cannot open raw RTCM output files";
        return false;
      }
      rover_rtcm_index_file_
          << "# CRC-validated RTCM3 bytes from the rover receiver; NMEA is excluded\n"
          << "batch_index,recording_elapsed_us,host_receive_unix_us,"
             "byte_offset,byte_size,stream_sequence,agent_dropped_bytes\n";
      base_rtcm_index_file_
          << "# Raw CORS/base RTCM bytes successfully sent to the Agent\n"
          << "batch_index,recording_elapsed_us,host_receive_unix_us,"
             "byte_offset,byte_size\n";

      writeManifest(false);
      if (write_failed_) {
        closeFiles();
        if (error != nullptr) {
          *error = write_error_.empty()
                       ? "cannot write in-progress dataset manifest"
                       : write_error_;
        }
        return false;
      }

      session_open_ = true;
      active_.store(true, std::memory_order_release);
      if (mode == DatasetRecordingMode::Full) {
        writer_ = std::thread([this]() { writerLoop(); });
      }
      return true;
    } catch (const std::exception& exception) {
      active_.store(false, std::memory_order_release);
      stop_writer_ = true;
      session_open_ = false;
      frame_jobs_.clear();
      lidar_jobs_.clear();
      queued_payload_bytes_ = 0;
      closeFiles();
      if (error != nullptr) {
        try {
          *error = std::string("dataset initialization failed: ") +
                   exception.what();
        } catch (...) {
          error->clear();
        }
      }
      return false;
    } catch (...) {
      active_.store(false, std::memory_order_release);
      stop_writer_ = true;
      session_open_ = false;
      frame_jobs_.clear();
      lidar_jobs_.clear();
      queued_payload_bytes_ = 0;
      closeFiles();
      if (error != nullptr) {
        try {
          *error = "dataset initialization failed";
        } catch (...) {
          error->clear();
        }
      }
      return false;
    }
  }

  void appendImu(const prism::ImuSample& sample) {
    try {
      if (!active_.load(std::memory_order_acquire) || sample.sensor_id >= 2) {
        return;
      }
      std::lock_guard<std::mutex> lock(mutex_);
      if (!active_.load(std::memory_order_relaxed) || !session_open_ ||
          write_failed_) {
        return;
      }
      if(received_policy_.raw8_companion)return;
      bool input_fault=false;
      if(received_policy_.enabled){
        const auto id=sample.sensor_id;
        input_fault=sample.sample_gap||!sample.timestamp_us||
          (imu_counts_[id]&&(uint16_t(sample.sample_id-received_imu_sequence_[id])!=1||sample.timestamp_us<=received_imu_stamp_[id]));
        received_imu_sequence_[id]=uint16_t(sample.sample_id);received_imu_stamp_[id]=sample.timestamp_us;
      }else{
      if (!isValidSynchronizedTimestamp(sample.timestamp_synced,
                                        sample.timestamp_us)) {
        ++unsynced_imu_samples_dropped_[sample.sensor_id];
      }
      bool admitted = false;
      try {
        admitted = startup_gate_.imu(sample.sensor_id, sample.timestamp_us,
            sample.sample_id,
            isValidSynchronizedTimestamp(sample.timestamp_synced, sample.timestamp_us),
            sample.sample_gap, recordingElapsedUs());
      } catch (const std::exception& e) {
        ++rejected_imu_;
        writeImuDiagnostic(sample, "rejected");
        write_failed_ = true;
        write_error_ = e.what();
        return;
      }
      if (!admitted) {
        ++startup_imu_[sample.sensor_id];
        writeImuDiagnostic(sample, "startup");
        return;
      }
      }
      writeImuDiagnostic(sample, "recording");
      if (write_failed_) return;

      constexpr double kStandardGravity = 9.80665;
      constexpr double kRadiansPerDegree =
          3.14159265358979323846 / 180.0;
      const uint64_t seconds = sample.timestamp_us / 1000000ULL;
      const uint64_t microseconds = sample.timestamp_us % 1000000ULL;
      auto& file = imu_files_[sample.sensor_id];
      file << seconds << '.' << std::setw(6) << std::setfill('0')
           << microseconds << std::setfill(' ') << std::fixed
           << std::setprecision(9);
      for (size_t axis = 0; axis < 3; ++axis) {
        file << ' ' << static_cast<double>(sample.accel_mg[axis]) *
                             kStandardGravity / 1000.0;
      }
      for (size_t axis = 0; axis < 3; ++axis) {
        file << ' ' << static_cast<double>(sample.gyro_mdps[axis]) *
                             kRadiansPerDegree / 1000.0;
      }
      file << '\n';
      if (!file.good()) {
        write_failed_ = true;
        write_error_ = "write failed (disk full or output path unavailable)";
        return;
      }
      ++imu_counts_[sample.sensor_id];
      if(input_fault){write_failed_=true;write_error_="IMU sequence/gap/time validation failed; original sample retained";}
    } catch (...) {
      markWriteFailedNoThrow("IMU dataset write failed");
    }
  }

  void appendFrameSet(
      uint32_t frame_id, uint64_t timestamp_us,
      const prism::VideoMeta& metadata,
      const std::array<std::vector<uint8_t>, 4>& jpeg_set) {
    try {
      if (!active_.load(std::memory_order_acquire) ||
          mode_.load(std::memory_order_relaxed) !=
              DatasetRecordingMode::Full) {
        return;
      }
      uint64_t frame_set_bytes = 0;
      for (const auto& jpeg : jpeg_set) {
        if (jpeg.size() >
            std::numeric_limits<uint64_t>::max() - frame_set_bytes) {
          markWriteFailedNoThrow("camera dataset frame is too large");
          return;
        }
        frame_set_bytes += jpeg.size();
      }
      std::lock_guard<std::mutex> lock(mutex_);
      if (!active_.load(std::memory_order_relaxed) || !session_open_ ||
          write_failed_) {
        return;
      }
      bool exposure_valid = metadata.valid && metadata.host_frame_id == frame_id;
      for (size_t i = 0; i < jpeg_set.size(); ++i)
        if (!jpeg_set[i].empty())
          exposure_valid = exposure_valid &&
              metadata.exposure_us[i] >= prism_viewer::dataset::datasetMinExposureUs(
                  received_policy_.device_model) &&
              metadata.exposure_us[i] <= prism::kCameraMaxExposureUs;
      if (!exposure_valid) {
        ++dropped_frame_sets_;
        return;
      }
      const uint64_t trigger_timestamp_us =
          metadata.trigger_time_ns / 1000ULL;
      if (!received_policy_.enabled&&(metadata.trigger_time_ns == 0 ||
          !isValidTimestamp(trigger_timestamp_us) ||
          timestamp_us != trigger_timestamp_us)) {
        ++dropped_frame_sets_;
        ++unsynced_camera_frame_sets_dropped_;
        return;
      }
      if (!admitTimestamp(StartupGate::Camera, timestamp_us)) {
        if (!write_failed_) ++startup_camera_;
        return;
      }
      /*
       * Bound both job count and payload bytes. A slow/removable destination
       * must drop frame sets instead of exhausting Viewer memory.
       */
      for(size_t c=0;c<4;++c)if(!jpeg_set[c].empty())++queue_received_images_[c];
      const auto drop=[&](const std::array<std::vector<uint8_t>,4>& images){
        ++dropped_frame_sets_;++queue_dropped_sets_;
        for(size_t c=0;c<4;++c)if(!images[c].empty())++queue_dropped_images_[c];
      };
      if(!queue_frames_||frame_set_bytes>queue_bytes_){
        drop(jpeg_set); // Cannot fit even an empty queue: preserve useful work.
        return;
      }
      while(!frame_jobs_.empty()&&(frame_jobs_.size()>=queue_frames_||
            queued_payload_bytes_>queue_bytes_-frame_set_bytes)){
        drop(frame_jobs_.front().jpeg);
        queued_payload_bytes_-=frame_jobs_.front().payload_bytes;
        frame_jobs_.pop_front();
      }
      if(queued_payload_bytes_>queue_bytes_-frame_set_bytes){
        // Remaining bytes belong to LiDAR, not disposable camera jobs.
        drop(jpeg_set);
        write_failed_=true;write_error_="recording queue full of non-camera data";
        return;
      }
      FrameSetJob job;
      job.frame_id = frame_id;
      job.timestamp_us = timestamp_us;
      job.exposure_us = metadata.exposure_us;
      job.payload_bytes = frame_set_bytes;
      job.jpeg = jpeg_set;
      frame_jobs_.push_back(std::move(job));
      queued_payload_bytes_ += frame_set_bytes;
      writer_wakeup_.notify_one();
    } catch (...) {
      markWriteFailedNoThrow("camera dataset queue allocation failed");
    }
  }

  void appendLidar(const prism::LidarPointBatch& batch) {
    try {
      if (!active_.load(std::memory_order_acquire) ||
          mode_.load(std::memory_order_relaxed) !=
              DatasetRecordingMode::Full ||
          !record_lidar_streams_.load(std::memory_order_relaxed) ||
          batch.points.empty()) {
        return;
      }
      if (batch.points.size() >
          std::numeric_limits<uint32_t>::max() / 24u) {
        markWriteFailedNoThrow("LiDAR dataset batch is too large");
        return;
      }
      if (!received_policy_.enabled&&(!isValidSynchronizedTimestamp(batch.timestamp_synced,
                                        batch.timestamp_utc_us) ||
          (batch.tai_offset_applied && !batch.timestamp_synced))) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (active_.load(std::memory_order_relaxed) && session_open_ &&
            !write_failed_) {
          ++dropped_lidar_batches_;
          dropped_lidar_points_ += batch.points.size();
          ++unsynced_lidar_batches_dropped_;
          unsynced_lidar_points_dropped_ += batch.points.size();
        }
        return;
      }
      LidarJob job;
      job.timestamp_us = batch.timestamp_utc_us;
      job.timestamp_raw = batch.timestamp_raw;
      job.time_interval_100ns = batch.time_interval_100ns;
      job.timestamp_synced = batch.timestamp_synced;
      job.tai_offset_applied = batch.tai_offset_applied;
      job.batch_id = batch.batch_id;
      job.model = static_cast<uint8_t>(batch.model);
      job.device_type = batch.device_type;
      job.time_type = batch.time_type;
      job.point_count = static_cast<uint32_t>(batch.points.size());
      job.points = prism::serializeLidarPoints(batch);
      job.payload_bytes = job.points.size();

      std::lock_guard<std::mutex> lock(mutex_);
      if (!active_.load(std::memory_order_relaxed) || !session_open_ ||
          write_failed_) {
        return;
      }
      constexpr size_t kMaximumQueuedLidarBatches = 512u;
      if (!admitTimestamp(StartupGate::Lidar, job.timestamp_us)) {
        if (!write_failed_) ++startup_lidar_;
        return;
      }
      if (lidar_jobs_.size() >= kMaximumQueuedLidarBatches ||
          job.payload_bytes > kMaximumQueuedFrameBytes ||
          queued_payload_bytes_ >
              kMaximumQueuedFrameBytes - job.payload_bytes) {
        ++dropped_lidar_batches_;
        dropped_lidar_points_ += job.point_count;
        return;
      }
      queued_payload_bytes_ += job.payload_bytes;
      lidar_jobs_.push_back(std::move(job));
      writer_wakeup_.notify_one();
    } catch (...) {
      markWriteFailedNoThrow("LiDAR dataset queue allocation failed");
    }
  }

  void appendLidarImu(const prism::LidarImuSample& sample) {
    try {
      if (!active_.load(std::memory_order_acquire) ||
          !record_lidar_streams_.load(std::memory_order_relaxed)) {
        return;
      }
      std::lock_guard<std::mutex> lock(mutex_);
      if (!active_.load(std::memory_order_relaxed) || !session_open_ ||
          write_failed_ || !lidar_imu_file_.is_open()) {
        return;
      }
      if (!received_policy_.enabled&&(!isValidSynchronizedTimestamp(sample.timestamp_synced,
                                        sample.timestamp_utc_us) ||
          (sample.tai_offset_applied && !sample.timestamp_synced))) {
        ++unsynced_lidar_imu_samples_dropped_;
        return;
      }
      if (!admitTimestamp(StartupGate::LidarImu, sample.timestamp_utc_us)) {
        if (!write_failed_) ++startup_lidar_imu_;
        return;
      }
      writeTumTimestamp(lidar_imu_file_, sample.timestamp_utc_us);
      lidar_imu_file_ << std::fixed << std::setprecision(9);
      for (double value : sample.accel_m_s2) lidar_imu_file_ << ' ' << value;
      for (double value : sample.gyro_rad_s) lidar_imu_file_ << ' ' << value;
      lidar_imu_file_ << ' ' << static_cast<unsigned>(sample.model) << ' '
                      << static_cast<unsigned>(sample.device_type) << ' '
                      << static_cast<unsigned>(sample.time_type) << ' '
                      << sample.sample_id << ' ' << sample.timestamp_raw_ns
                      << ' '
                      << (sample.timestamp_synced ? 1 : 0) << ' '
                      << (sample.tai_offset_applied ? 1 : 0) << '\n';
      if (!lidar_imu_file_.good()) {
        write_failed_ = true;
        write_error_ = "LiDAR IMU dataset write failed";
        return;
      }
      ++lidar_imu_sample_count_;
    } catch (...) {
      markWriteFailedNoThrow("LiDAR IMU dataset write failed");
    }
  }

  void appendRoverRtcm(const prism::RoverRtcmChunkView& chunk) {
    try {
      if (!active_.load(std::memory_order_acquire) || chunk.data == nullptr ||
          chunk.data_size == 0U) {
        return;
      }
      const auto received_at = std::chrono::steady_clock::now();
      const uint64_t received_unix_us = wallClockUs();
      std::lock_guard<std::mutex> lock(mutex_);
      if (!active_.load(std::memory_order_relaxed) || !session_open_ ||
          write_failed_ || !rover_rtcm_data_file_.is_open() ||
          !rover_rtcm_index_file_.is_open()) {
        return;
      }
      const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
          received_at - start_steady_time_).count();
      const uint64_t offset = rover_rtcm_byte_count_;
      rover_rtcm_data_file_.write(
          reinterpret_cast<const char*>(chunk.data),
          static_cast<std::streamsize>(chunk.data_size));
      rover_rtcm_index_file_
          << rover_rtcm_batch_count_ << ','
          << (elapsed > 0 ? static_cast<uint64_t>(elapsed) : 0U) << ','
          << received_unix_us << ',' << offset << ',' << chunk.data_size
          << ',' << chunk.sequence << ',' << chunk.dropped_bytes << '\n';
      if (!rover_rtcm_data_file_.good() ||
          !rover_rtcm_index_file_.good()) {
        write_failed_ = true;
        write_error_ = "rover RTCM dataset write failed";
        return;
      }
      ++rover_rtcm_batch_count_;
      rover_rtcm_byte_count_ += chunk.data_size;
      rover_rtcm_agent_dropped_bytes_ =
          std::max(rover_rtcm_agent_dropped_bytes_, chunk.dropped_bytes);
    } catch (...) {
      markWriteFailedNoThrow("rover RTCM dataset write failed");
    }
  }

  void appendBaseRtcm(
      const uint8_t* data, size_t size,
      std::chrono::steady_clock::time_point received_at) {
    try {
      if (!active_.load(std::memory_order_acquire) || data == nullptr ||
          size == 0U) {
        return;
      }
      const uint64_t received_unix_us = wallClockUs();
      std::lock_guard<std::mutex> lock(mutex_);
      if (!active_.load(std::memory_order_relaxed) || !session_open_ ||
          write_failed_ || !base_rtcm_data_file_.is_open() ||
          !base_rtcm_index_file_.is_open()) {
        return;
      }
      const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
          received_at - start_steady_time_).count();
      const uint64_t offset = base_rtcm_byte_count_;
      base_rtcm_data_file_.write(
          reinterpret_cast<const char*>(data),
          static_cast<std::streamsize>(size));
      base_rtcm_index_file_
          << base_rtcm_batch_count_ << ','
          << (elapsed > 0 ? static_cast<uint64_t>(elapsed) : 0U) << ','
          << received_unix_us << ',' << offset << ',' << size << '\n';
      if (!base_rtcm_data_file_.good() || !base_rtcm_index_file_.good()) {
        write_failed_ = true;
        write_error_ = "base RTCM dataset write failed";
        return;
      }
      ++base_rtcm_batch_count_;
      base_rtcm_byte_count_ += size;
    } catch (...) {
      markWriteFailedNoThrow("base RTCM dataset write failed");
    }
  }


  void appendGnss(prism::GnssObservations batch,
                  std::chrono::steady_clock::time_point query_started,
                  bool query_error = false) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_.load() || !gnss_writer_ || query_started < start_steady_time_) return;
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        query_started - start_steady_time_).count();
    gnss_writer_->append(std::move(batch), static_cast<uint64_t>(elapsed), query_error);
    if (!gnss_writer_->error().empty()) {
      write_failed_ = true;
      write_error_ = "GNSS dataset write failed: " + gnss_writer_->error();
    }
  }

  void appendGnssRaw(prism::GnssRawBatch batch,
                     std::chrono::steady_clock::time_point query_started,bool error=false) {
    std::lock_guard<std::mutex> lock(mutex_);
    if(!active_.load()||!gnss_writer_||query_started<start_steady_time_) return;
    const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(query_started-start_steady_time_).count();
    gnss_writer_->appendRaw(std::move(batch),uint64_t(elapsed),error);
    if(!gnss_writer_->error().empty()) {
      write_failed_=true;write_error_="Raw GNSS dataset write failed: "+gnss_writer_->error();
    }
  }

  void appendTimeSync(const prism::DeviceInfo& info,
                      TimeSyncProvider provider,
                      uint64_t rk_system_time_us) {
    try {
      if (!active_.load(std::memory_order_acquire)) return;
      const auto now = std::chrono::steady_clock::now();
      std::lock_guard<std::mutex> lock(mutex_);
      if (!active_.load(std::memory_order_relaxed) || !session_open_ ||
          write_failed_ || !time_sync_file_.is_open()) {
        return;
      }

      if (!received_policy_.enabled&&info.sensor_board_time_synced &&
          provider != TimeSyncProvider::LegacyUnknown &&
          datasetTimestampDomainForProvider(provider) != timestamp_domain_) {
        write_failed_ = true;
        write_error_ =
            "sensor time domain changed during recording; restart recording";
        return;
      }

      const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
          now - start_steady_time_).count();
      const uint64_t elapsed_us =
          static_cast<uint64_t>(std::max<int64_t>(0, elapsed));
      if (have_last_time_sync_provider_ &&
          provider != last_time_sync_provider_) {
        ++time_sync_transition_count_;
      }

      time_sync_file_
          << time_sync_sample_count_ << ',' << elapsed_us << ','
          << wallClockUs() << ',' << rk_system_time_us << ','
          << info.info_version << ',' << (info.sensor_board_online ? 1 : 0)
          << ',' << (info.sensor_board_time_synced ? 1 : 0) << ','
          << static_cast<unsigned>(provider) << ','
          << timeSyncProviderName(provider) << ','
          << static_cast<unsigned>(info.imu_time_synced_mask) << ','
          << info.sensor_board_error_flags << '\n';
      if (!time_sync_file_.good()) {
        write_failed_ = true;
        write_error_ = "time-sync status dataset write failed";
        return;
      }
      last_time_sync_provider_ = provider;
      have_last_time_sync_provider_ = true;
      ++time_sync_sample_count_;
    } catch (...) {
      markWriteFailedNoThrow("time-sync status dataset write failed");
    }
  }

  DatasetRecordingSummary stop() {
    active_.store(false, std::memory_order_release);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stop_writer_ = true;
    }
    writer_wakeup_.notify_all();
    if (writer_.joinable()) writer_.join();

    std::lock_guard<std::mutex> lock(mutex_);
    DatasetRecordingSummary summary;
    summary.mode = mode_.load(std::memory_order_relaxed);
    summary.had_session = session_open_;
    summary.sample_count = imu_counts_;
    summary.image_count = image_counts_;
    summary.dropped_frame_sets = dropped_frame_sets_;
    summary.camera_loss={queue_dropped_images_,dropped_frame_sets_-queue_dropped_sets_,partial_frame_sets_};
    summary.lidar_batch_count = lidar_batch_count_;
    summary.lidar_point_count = lidar_point_count_;
    summary.dropped_lidar_batches = dropped_lidar_batches_;
    summary.dropped_lidar_points = dropped_lidar_points_;
    summary.lidar_imu_sample_count = lidar_imu_sample_count_;
    summary.rover_rtcm_batch_count = rover_rtcm_batch_count_;
    summary.rover_rtcm_byte_count = rover_rtcm_byte_count_;
    summary.rover_rtcm_agent_dropped_bytes =
        rover_rtcm_agent_dropped_bytes_;
    summary.base_rtcm_batch_count = base_rtcm_batch_count_;
    summary.base_rtcm_byte_count = base_rtcm_byte_count_;
    summary.time_sync_sample_count = time_sync_sample_count_;
    summary.time_sync_transition_count = time_sync_transition_count_;
    summary.unsynced_imu_samples_dropped =
        unsynced_imu_samples_dropped_;
    summary.unsynced_camera_frame_sets_dropped =
        unsynced_camera_frame_sets_dropped_;
    summary.unsynced_lidar_batches_dropped =
        unsynced_lidar_batches_dropped_;
    summary.unsynced_lidar_points_dropped =
        unsynced_lidar_points_dropped_;
    summary.unsynced_lidar_imu_samples_dropped =
        unsynced_lidar_imu_samples_dropped_;
    if (!session_open_) return summary;

    validateRequiredStreams();
    closeFiles();
    writeManifest(!write_failed_);
    summary.success = !write_failed_;
    summary.error = write_error_;
    if (!summary.success && summary.error.empty()) {
      summary.error = "failed to flush dataset recording";
    }
    session_open_ = false;
    return summary;
  }

  bool isActive() const {
    return active_.load(std::memory_order_acquire);
  }
  prism_viewer::ui::RecordingCameraLoss cameraLoss() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {queue_dropped_images_,dropped_frame_sets_-queue_dropped_sets_,partial_frame_sets_};
  }

  bool startupReady() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return received_policy_.enabled||startup_gate_.ready();
  }

  std::string pollError() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_open_ && !write_failed_ && !received_policy_.enabled) {
      try { startup_gate_.checkTimeout(recordingElapsedUs()); }
      catch (const std::exception& e) { write_failed_ = true; write_error_ = e.what(); }
    }
    return write_failed_ ? write_error_ : std::string{};
  }

 private:
  using StartupGate = prism_viewer::dataset::RecordingStartupGate;
  uint64_t recordingElapsedUs() const {
    return static_cast<uint64_t>(std::max<int64_t>(0,
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start_steady_time_).count()));
  }
  // Called with mutex_ held. Once recording has begun, never reopen the gate
  // to hide a later regression: stop and mark the dataset incomplete instead.
  bool admitTimestamp(StartupGate::Stream stream, uint64_t timestamp) {
    if(received_policy_.enabled)return true; // Original source flags are stored with LiDAR records.
    try {
      startup_gate_.checkTimeout(recordingElapsedUs());
      return startup_gate_.admit(stream, timestamp);
    } catch (const std::exception& e) {
      write_failed_ = true;
      write_error_ = e.what();
      return false;
    }
  }
  void writeImuDiagnostic(const prism::ImuSample& sample, const char* phase) {
    imu_metadata_file_ << phase << ',' << unsigned(sample.sensor_id) << ','
        << sample.timestamp_us << ',' << sample.sample_id << ','
        << sample.timestamp_synced << ',' << sample.sample_gap << ',' << recordingElapsedUs();
    for (auto v : sample.accel_mg) imu_metadata_file_ << ',' << v;
    for (auto v : sample.gyro_mdps) imu_metadata_file_ << ',' << v;
    imu_metadata_file_ << ',' << unsigned(sample.format) << ',' << sample.flags
      << ',' << sample.fsync_event << ',' << sample.fsync_delay_valid << ',' << sample.temp_milli_c;
    imu_metadata_file_ << '\n';
    if (!imu_metadata_file_.good()) {
      write_failed_ = true;
      write_error_ = "IMU diagnostic write failed";
    }
  }
  struct FrameSetJob {
    uint32_t frame_id = 0;
    uint64_t timestamp_us = 0;
    uint64_t payload_bytes = 0;
    std::array<uint32_t, 4> exposure_us{};
    std::array<std::vector<uint8_t>, 4> jpeg;
  };

  struct LidarJob {
    uint64_t timestamp_us = 0;
    uint64_t timestamp_raw = 0;
    uint64_t payload_bytes = 0;
    uint32_t batch_id = 0;
    uint32_t point_count = 0;
    uint8_t model = 0;
    uint8_t device_type = 0;
    uint8_t time_type = 0;
    uint16_t time_interval_100ns = 0;
    bool timestamp_synced = false;
    bool tai_offset_applied = false;
    std::vector<uint8_t> points;
  };

  static bool isDatasetDataContainer(const std::filesystem::path& path) {
    if (path.extension() != std::filesystem::path(".bin")) return false;
    const auto stem = path.stem().native();
    const auto camera_prefix =
        std::filesystem::path("camera-data-").native();
    const auto lidar_prefix = std::filesystem::path("lidar-data-").native();
    const auto starts_with = [&stem](const auto& prefix) {
      return stem.size() >= prefix.size() &&
             std::equal(prefix.begin(), prefix.end(), stem.begin());
    };
    return starts_with(camera_prefix) || starts_with(lidar_prefix);
  }

  static uint64_t wallClockUs() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
  }

  static bool isPlausibleRkClockRealtimeUs(uint64_t timestamp_us) {
    // Reject local/monotonic counters while allowing archived RK
    // CLOCK_REALTIME values from well before the product release.
    constexpr uint64_t kMinimumRkClockRealtimeUs = 100000000000000ULL;
    return timestamp_us >= kMinimumRkClockRealtimeUs;
  }

  bool isValidTimestamp(uint64_t timestamp_us) const {
    return timestamp_domain_ == DatasetTimestampDomain::SensorBoardBoot ||
           isPlausibleRkClockRealtimeUs(timestamp_us);
  }

  bool isValidSynchronizedTimestamp(bool synchronized,
                                    uint64_t timestamp_us) const {
    return synchronized && isValidTimestamp(timestamp_us);
  }

  static void writeTumTimestamp(std::ostream& stream, uint64_t timestamp_us) {
    stream << timestamp_us / 1000000ULL << '.' << std::setw(6)
           << std::setfill('0') << timestamp_us % 1000000ULL
           << std::setfill(' ');
  }

  void writerLoop() noexcept {
    try {
      writerLoopImpl();
    } catch (...) {
      markWriteFailedNoThrow("dataset writer failed");
    }
  }

  void writerLoopImpl() {
    for (;;) {
      std::optional<FrameSetJob> frame_job;
      std::optional<LidarJob> lidar_job;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        writer_wakeup_.wait(lock, [this]() {
          return stop_writer_ || !frame_jobs_.empty() ||
                 !lidar_jobs_.empty();
        });
        if (frame_jobs_.empty() && lidar_jobs_.empty()) {
          if (stop_writer_) return;
          continue;
        }
        const bool take_frame = shouldTakeFrameJob(
            !frame_jobs_.empty(), !lidar_jobs_.empty(),
            frame_jobs_.empty() ? 0 : frame_jobs_.front().timestamp_us,
            lidar_jobs_.empty() ? 0 : lidar_jobs_.front().timestamp_us);
        if (take_frame) {
          frame_job.emplace(std::move(frame_jobs_.front()));
          frame_jobs_.pop_front();
          queued_payload_bytes_ =
              queued_payload_bytes_ >= frame_job->payload_bytes
                  ? queued_payload_bytes_ - frame_job->payload_bytes
                  : 0;
        } else {
          lidar_job.emplace(std::move(lidar_jobs_.front()));
          lidar_jobs_.pop_front();
          queued_payload_bytes_ =
              queued_payload_bytes_ >= lidar_job->payload_bytes
                  ? queued_payload_bytes_ - lidar_job->payload_bytes
                  : 0;
        }
      }
      if (frame_job.has_value()) {
        if(before_write_)before_write_();
        writeFrameJob(*frame_job);
      } else if (lidar_job.has_value()) {
        writeLidarJob(*lidar_job);
      }
    }
  }

  void writeFrameJob(const FrameSetJob& job) {
    uint64_t frame_set_bytes = 0;
    for (const auto& jpeg : job.jpeg) frame_set_bytes += jpeg.size();
    if (!camera_chunk_file_.is_open() ||
        (camera_chunk_size_ != 0 &&
         camera_chunk_size_ + frame_set_bytes > kCameraChunkTargetBytes)) {
      if (!openNextCameraChunk()) {
        markWriteFailedNoThrow("cannot open camera data container");
        return;
      }
    }

    std::array<uint64_t, 4> offsets{};
    bool payload_ok = true;
    for (size_t camera = 0; camera < job.jpeg.size(); ++camera) {
      if (job.jpeg[camera].empty()) continue;
      offsets[camera] = camera_chunk_size_;
      camera_chunk_file_.write(
          reinterpret_cast<const char*>(job.jpeg[camera].data()),
          static_cast<std::streamsize>(job.jpeg[camera].size()));
      if (!camera_chunk_file_.good()) {
        payload_ok = false;
        break;
      }
      camera_chunk_size_ += job.jpeg[camera].size();
    }
    if (!payload_ok) {
      markWriteFailedNoThrow("camera data container write failed");
      return;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (write_failed_) return;
    if (std::any_of(job.jpeg.begin(), job.jpeg.end(),
                    [](const auto& image) { return image.empty(); }))
      ++partial_frame_sets_;
    for (size_t camera = 0; camera < job.jpeg.size(); ++camera) {
      if (job.jpeg[camera].empty()) continue;
      writeTumTimestamp(camera_index_files_[camera], job.timestamp_us);
      camera_index_files_[camera]
          << ' ' << camera_chunk_name_ << ' ' << offsets[camera] << ' '
          << job.jpeg[camera].size() << ' ' << job.exposure_us[camera]
          << '\n';
      if (!camera_index_files_[camera].good()) {
        write_failed_ = true;
        write_error_ = "camera index write failed";
        break;
      }
      ++image_counts_[camera];
    }
  }

  void writeLidarJob(const LidarJob& job) {
    if (!lidar_chunk_file_.is_open() ||
        (lidar_chunk_size_ != 0 &&
         lidar_chunk_size_ + job.points.size() >
             kCameraChunkTargetBytes)) {
      if (!openNextLidarChunk()) {
        markWriteFailedNoThrow("cannot open LiDAR data container");
        return;
      }
    }
    const uint64_t offset = lidar_chunk_size_;
    lidar_chunk_file_.write(
        reinterpret_cast<const char*>(job.points.data()),
        static_cast<std::streamsize>(job.points.size()));
    if (!lidar_chunk_file_.good()) {
      markWriteFailedNoThrow("LiDAR data container write failed");
      return;
    }
    lidar_chunk_size_ += job.points.size();

    std::lock_guard<std::mutex> lock(mutex_);
    if (write_failed_) return;
    writeTumTimestamp(lidar_index_file_, job.timestamp_us);
    lidar_index_file_ << ' ' << lidar_chunk_name_ << ' ' << offset << ' '
                      << job.points.size() << ' ' << job.point_count << ' '
                      << static_cast<unsigned>(job.model) << ' '
                      << static_cast<unsigned>(job.device_type) << ' '
                      << static_cast<unsigned>(job.time_type) << ' '
                      << job.batch_id << ' ' << job.timestamp_raw << ' '
                      << job.time_interval_100ns << ' '
                      << (job.timestamp_synced ? 1 : 0) << ' '
                      << (job.tai_offset_applied ? 1 : 0) << '\n';
    if (!lidar_index_file_.good()) {
      write_failed_ = true;
      write_error_ = "LiDAR index write failed";
      return;
    }
    ++lidar_batch_count_;
    lidar_point_count_ += job.point_count;
  }

  bool openNextCameraChunk() {
    if (camera_chunk_file_.is_open()) {
      camera_chunk_file_.flush();
      const bool flushed = camera_chunk_file_.good();
      camera_chunk_file_.close();
      if (!flushed || camera_chunk_file_.fail()) return false;
    }
    std::ostringstream name;
    name << "camera-data-" << std::setw(4) << std::setfill('0')
         << camera_chunk_index_++ << ".bin";
    camera_chunk_name_ = name.str();
    camera_chunk_file_.open(root_ / camera_chunk_name_,
                            std::ios::out | std::ios::binary |
                                std::ios::trunc);
    camera_chunk_size_ = 0;
    return camera_chunk_file_.is_open();
  }

  bool openNextLidarChunk() {
    if (lidar_chunk_file_.is_open()) {
      lidar_chunk_file_.flush();
      const bool flushed = lidar_chunk_file_.good();
      lidar_chunk_file_.close();
      if (!flushed || lidar_chunk_file_.fail()) return false;
    }
    std::ostringstream name;
    name << "lidar-data-" << std::setw(4) << std::setfill('0')
         << lidar_chunk_index_++ << ".bin";
    lidar_chunk_name_ = name.str();
    lidar_chunk_file_.open(root_ / lidar_chunk_name_,
                           std::ios::out | std::ios::binary |
                               std::ios::trunc);
    lidar_chunk_size_ = 0;
    return lidar_chunk_file_.is_open();
  }

  void markWriteFailedNoThrow(const char* error) noexcept {
    try {
      std::lock_guard<std::mutex> lock(mutex_);
      write_failed_ = true;
      if (write_error_.empty()) write_error_ = error;
    } catch (...) {
      // The recorder must never terminate the Viewer from a worker callback.
    }
  }

  void validateRequiredStreams() {
    if(received_policy_.enabled){
      if(rover_rtcm_agent_dropped_bytes_&&!write_failed_){write_failed_=true;write_error_="RTCM source dropped bytes";}
      return; // Missing devices do not invalidate data from present streams.
    }
    std::vector<std::string> missing;
    for (unsigned id = 0; id < 2; ++id)
      if ((startup_gate_.requiredMask() & (1u << id)) && !imu_counts_[id])
        missing.push_back("synchronized onboard IMU" + std::to_string(id) + " samples");
    const bool imu_only = mode_.load(std::memory_order_relaxed) ==
                          DatasetRecordingMode::ImuOnly;
    if (!imu_only &&
        std::any_of(image_counts_.begin(), image_counts_.end(),
                    [](uint64_t count) { return count == 0; })) {
      missing.push_back("synchronized four-camera frame sets");
    }
    const bool has_lidar_streams =
        record_lidar_streams_.load(std::memory_order_relaxed);
    if (has_lidar_streams && !imu_only && lidar_batch_count_ == 0) {
      missing.push_back("synchronized LiDAR point batches");
    }
    if (has_lidar_streams && lidar_has_imu_ && lidar_imu_sample_count_ == 0) {
      missing.push_back("synchronized LiDAR IMU samples");
    }
    if (time_sync_sample_count_ == 0) {
      missing.push_back("time-sync status snapshots");
    }
    if (rover_rtcm_agent_dropped_bytes_ != 0U) {
      write_failed_ = true;
      if (write_error_.empty()) {
        write_error_ = "Agent dropped " +
                       std::to_string(rover_rtcm_agent_dropped_bytes_) +
                       " rover RTCM bytes before USB delivery";
      }
      return;
    }
    if (partial_frame_sets_ != 0) {
      write_failed_ = true;
      if (write_error_.empty()) write_error_ = "Dataset preserves surviving images, but contains " +
          std::to_string(partial_frame_sets_) + " partial camera frame sets";
    }
    if (missing.empty()) return;

    write_failed_ = true;
    if (write_error_.empty()) {
      std::ostringstream detail;
      detail << "aligned dataset contains no ";
      for (size_t index = 0; index < missing.size(); ++index) {
        if (index != 0) detail << (index + 1 == missing.size() ? " or " : ", ");
        detail << missing[index];
      }
      detail << "; unsynchronized samples are never recorded";
      write_error_ = detail.str();
    }
  }

  void writeManifest(bool complete) {
    if (gnss_writer_) gnss_stats_ = gnss_writer_->stats();
    std::ostringstream manifest;
    manifest.imbue(std::locale::classic());
    const bool imu_only = mode_.load(std::memory_order_relaxed) ==
                          DatasetRecordingMode::ImuOnly;
    const bool has_lidar_streams =
        record_lidar_streams_.load(std::memory_order_relaxed);
    const uint64_t recording_host_end_unix_us = wallClockUs();
    manifest << "format=prism-dataset-v6\n"
             << "device_model="<<received_policy_.device_model<<"\n"
             << "device_serial="<<received_policy_.device_serial<<"\n"
             << "recording_stream_policy="<<(received_policy_.enabled?"all-received":"legacy-aligned")<<"\n"
             << "onboard_imu_writer="<<(received_policy_.raw8_companion?"raw8-companion":"dataset")<<"\n"
             << "complete=" << (complete ? 1 : 0) << "\n"
             << "recording_mode="
             << (imu_only ? "imu-only" : "full")
             << "\n"
             << "image_storage="
             << (imu_only ? "none" : "chunk-v1")
             << "\n"
             << "camera_index="
             << (imu_only ? "none" : "chunk-v2-with-actual-exposure")
             << "\n"
             << "time_domain="
             << (timestamp_domain_ == DatasetTimestampDomain::UnixUtc
                     ? "rk-clock-realtime"
                     : "sensor-board-clock")
             << "\n"
             << "timestamp_epoch="
             << (timestamp_domain_ == DatasetTimestampDomain::UnixUtc
                     ? "unix"
                     : "boot")
             << "\n"
             << "timestamp_policy="<<(received_policy_.enabled?"source-preserved-see-per-stream-flags":"strict-synchronized-sensor-time")<<"\n"
             << "alignment="<<(received_policy_.enabled?"not-asserted":"common-device-time-domain")<<"\n"
             << "timestamp_resolution_us=1\n"
             << "camera_timestamp_reference=trig0-rising-edge\n"
             << "lidar_timestamp_reference=batch-base\n"
             << "point_deskew=none\n"
             << "lidar_storage="
             << (!imu_only && has_lidar_streams
                     ? "cartesian-mm-chunk-v3-with-point-time"
                     : "none")
             << "\n"
             << "lidar_imu_storage="
             << (has_lidar_streams && lidar_has_imu_ ? "tum-si-v2-with-time-source" : "none")
             << "\n"
             << "rover_rtcm_storage=raw-rtcm3-v1\n"
             << "rover_rtcm_index=csv-v1\n"
             << "base_rtcm_storage=raw-rtcm-v1\n"
             << "base_rtcm_index=csv-v1\n"
             << "time_sync_storage=csv-v1\n"
             << "gnss_storage=receiver-observations-v1\n"
             << "gnss_observations=" << gnss_stats_.observations << "\n"
             << "gnss_receiver_samples=" << gnss_stats_.gnss << "\n"
             << "gnss_receiver_rtk_samples=" << gnss_stats_.rtk << "\n"
             << "gnss_quality_samples=" << gnss_stats_.quality << "\n"
             << "gnss_cache_gap_events=" << gnss_stats_.gap_events << "\n"
             << "gnss_query_errors=" << gnss_stats_.query_errors << "\n"
             << "gnss_raw_storage=receiver-cors-bytes-v1\n"
             << "gnss_raw_bytes=" << gnss_stats_.receiver_raw_bytes << "\n"
             << "cors_rtcm_bytes=" << gnss_stats_.cors_raw_bytes << "\n"
             << "gnss_raw_gap_events=" << gnss_stats_.raw_gap_events << "\n"
             << "gnss_raw_query_errors=" << gnss_stats_.raw_query_errors << "\n"
             << "chunk_target_bytes=" << kCameraChunkTargetBytes << "\n"
             << "payload_write_buffer_bytes=4194304\n"
             << "startup_policy="<<(received_policy_.enabled?"immediate-received-streams":"internal-imu-stable-250ms")<<"\n"
             << "startup_required_imu_mask=" << (received_policy_.enabled?0:startup_gate_.requiredMask()) << "\n"
             << "startup_ready=" << (received_policy_.enabled||startup_gate_.ready()) << "\n"
             << "recording_start_us=" << startup_gate_.start_us << "\n"
             << "startup_elapsed_us=" << startup_gate_.ready_elapsed_us << "\n"
             << "startup_imu0_samples=" << startup_imu_[0] << "\n"
             << "startup_imu1_samples=" << startup_imu_[1] << "\n"
             << "startup_imu0_backsteps=" << startup_gate_.backsteps[0] << "\n"
             << "startup_imu1_backsteps=" << startup_gate_.backsteps[1] << "\n"
             << "startup_camera_frame_sets=" << startup_camera_ << "\n"
             << "startup_lidar_batches=" << startup_lidar_ << "\n"
             << "startup_lidar_imu_samples=" << startup_lidar_imu_ << "\n"
             << "rejected_imu_samples=" << rejected_imu_ << "\n"
             << "imu_diagnostics=imu_metadata.csv\n"
             << "start_unix_us=" << start_unix_us_ << "\n"
             << "end_unix_us=" << recording_host_end_unix_us << "\n"
             << "recording_host_start_unix_us=" << start_unix_us_ << "\n"
             << "recording_host_end_unix_us="
             << recording_host_end_unix_us << "\n"
             << "imu0_samples=" << imu_counts_[0] << "\n"
             << "imu1_samples=" << imu_counts_[1] << "\n"
             << "unsynced_imu0_samples_dropped="
             << unsynced_imu_samples_dropped_[0] << "\n"
             << "unsynced_imu1_samples_dropped="
             << unsynced_imu_samples_dropped_[1] << "\n"
             << "partial_camera_frame_sets=" << partial_frame_sets_ << "\n"
             << "dropped_frame_sets=" << dropped_frame_sets_ << "\n"
             << "queue_policy=drop_oldest_queued\n"
             << "camera_queue_dropped_frame_sets=" << queue_dropped_sets_ << "\n"
             << "dropped_frames_total=" << (queue_dropped_images_[0]+queue_dropped_images_[1]+queue_dropped_images_[2]+queue_dropped_images_[3]) << "\n"
             << "frames_complete=" << (complete&&!dropped_frame_sets_&&!partial_frame_sets_) << "\n"
             << "unsynced_camera_frame_sets_dropped="
             << unsynced_camera_frame_sets_dropped_ << "\n"
             << "lidar_batches=" << lidar_batch_count_ << "\n"
             << "lidar_points=" << lidar_point_count_ << "\n"
             << "dropped_lidar_batches=" << dropped_lidar_batches_ << "\n"
             << "dropped_lidar_points=" << dropped_lidar_points_ << "\n"
             << "unsynced_lidar_batches_dropped="
             << unsynced_lidar_batches_dropped_ << "\n"
             << "unsynced_lidar_points_dropped="
             << unsynced_lidar_points_dropped_ << "\n"
             << "lidar_imu_samples=" << lidar_imu_sample_count_ << "\n"
             << "rover_rtcm_batches=" << rover_rtcm_batch_count_ << "\n"
             << "rover_rtcm_bytes=" << rover_rtcm_byte_count_ << "\n"
             << "rover_rtcm_agent_dropped_bytes="
             << rover_rtcm_agent_dropped_bytes_ << "\n"
             << "base_rtcm_batches=" << base_rtcm_batch_count_ << "\n"
             << "base_rtcm_bytes=" << base_rtcm_byte_count_ << "\n"
             << "time_sync_samples=" << time_sync_sample_count_ << "\n"
             << "time_sync_provider_transitions="
             << time_sync_transition_count_ << "\n"
             << "unsynced_lidar_imu_samples_dropped="
             << unsynced_lidar_imu_samples_dropped_ << "\n";
    for (size_t camera = 0; camera < image_counts_.size(); ++camera) {
      manifest << "camera" << camera << "_images=" << image_counts_[camera]
               << "\ncamera" << camera << "_received=" << queue_received_images_[camera]
               << "\ncamera" << camera << "_dropped=" << queue_dropped_images_[camera] << "\n";
    }
    if (!manifest.good()) {
      write_failed_ = true;
      if (write_error_.empty()) write_error_ = "dataset manifest write failed";
      return;
    }
    const std::string contents = manifest.str();
    QSaveFile output(fromFilesystemPath(root_ / (received_policy_.raw8_companion?"streams.info":"dataset.info")));
    output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly)) {
      write_failed_ = true;
      if (write_error_.empty()) write_error_ = "cannot write dataset manifest";
      return;
    }
    const qint64 expected_size = static_cast<qint64>(contents.size());
    if (output.write(contents.data(), expected_size) != expected_size ||
        !output.commit()) {
      write_failed_ = true;
      if (write_error_.empty()) {
        write_error_ = "cannot commit dataset manifest";
      }
    }
  }

  void closeFiles() {
    if (gnss_writer_) {
      gnss_writer_->finish();
      gnss_stats_ = gnss_writer_->stats();
      if (!gnss_writer_->error().empty()) {
        write_failed_ = true;
        write_error_ = "GNSS dataset write failed: " + gnss_writer_->error();
      }
      gnss_writer_.reset();
    }
    if (imu_metadata_file_.is_open()) {
      imu_metadata_file_.flush();
      if (!imu_metadata_file_.good()) write_failed_ = true;
      imu_metadata_file_.close();
    }
    for (auto& file : imu_files_) {
      if (!file.is_open()) continue;
      file.flush();
      if (!file.good()) write_failed_ = true;
      file.close();
    }
    for (auto& file : camera_index_files_) {
      if (!file.is_open()) continue;
      file.flush();
      if (!file.good()) write_failed_ = true;
      file.close();
    }
    if (camera_chunk_file_.is_open()) {
      camera_chunk_file_.flush();
      if (!camera_chunk_file_.good()) write_failed_ = true;
      camera_chunk_file_.close();
    }
    if (lidar_index_file_.is_open()) {
      lidar_index_file_.flush();
      if (!lidar_index_file_.good()) write_failed_ = true;
      lidar_index_file_.close();
    }
    if (lidar_chunk_file_.is_open()) {
      lidar_chunk_file_.flush();
      if (!lidar_chunk_file_.good()) write_failed_ = true;
      lidar_chunk_file_.close();
    }
    if (lidar_imu_file_.is_open()) {
      lidar_imu_file_.flush();
      if (!lidar_imu_file_.good()) write_failed_ = true;
      lidar_imu_file_.close();
    }
    if (rover_rtcm_data_file_.is_open()) {
      rover_rtcm_data_file_.flush();
      if (!rover_rtcm_data_file_.good()) write_failed_ = true;
      rover_rtcm_data_file_.close();
    }
    if (rover_rtcm_index_file_.is_open()) {
      rover_rtcm_index_file_.flush();
      if (!rover_rtcm_index_file_.good()) write_failed_ = true;
      rover_rtcm_index_file_.close();
    }
    if (base_rtcm_data_file_.is_open()) {
      base_rtcm_data_file_.flush();
      if (!base_rtcm_data_file_.good()) write_failed_ = true;
      base_rtcm_data_file_.close();
    }
    if (base_rtcm_index_file_.is_open()) {
      base_rtcm_index_file_.flush();
      if (!base_rtcm_index_file_.good()) write_failed_ = true;
      base_rtcm_index_file_.close();
    }
    if (time_sync_file_.is_open()) {
      time_sync_file_.flush();
      if (!time_sync_file_.good()) write_failed_ = true;
      time_sync_file_.close();
    }
  }

  static constexpr uint64_t kCameraChunkTargetBytes =
      1ULL * 1024ULL * 1024ULL * 1024ULL;
  static constexpr uint64_t kMaximumQueuedFrameBytes =
      128ULL * 1024ULL * 1024ULL;
  mutable std::mutex mutex_;
  size_t queue_frames_;
  uint64_t queue_bytes_;
  std::function<void()> before_write_;
  std::array<uint64_t,4> queue_dropped_images_{},queue_received_images_{};
  uint64_t queue_dropped_sets_=0;
  std::unique_ptr<prism_gnss_dataset::BufferedWriter> gnss_writer_;
  prism_gnss_dataset::Stats gnss_stats_;
  std::condition_variable writer_wakeup_;
  std::thread writer_;
  std::deque<FrameSetJob> frame_jobs_;
  std::deque<LidarJob> lidar_jobs_;
  std::vector<char> camera_buffer_, lidar_buffer_;
  std::ofstream imu_metadata_file_;
  StartupGate startup_gate_;
  ReceivedStreamsPolicy received_policy_;
  std::array<uint16_t,2> received_imu_sequence_{};
  std::array<uint64_t,2> received_imu_stamp_{};
  bool lidar_has_imu_ = true;
  std::array<uint64_t, 2> startup_imu_{};
  uint64_t startup_camera_ = 0, startup_lidar_ = 0, startup_lidar_imu_ = 0, rejected_imu_ = 0;
  std::array<std::ofstream, 2> imu_files_;
  std::array<std::ofstream, 4> camera_index_files_;
  std::ofstream camera_chunk_file_;
  std::ofstream lidar_index_file_;
  std::ofstream lidar_chunk_file_;
  std::ofstream lidar_imu_file_;
  std::ofstream rover_rtcm_data_file_;
  std::ofstream rover_rtcm_index_file_;
  std::ofstream base_rtcm_data_file_;
  std::ofstream base_rtcm_index_file_;
  std::ofstream time_sync_file_;
  std::filesystem::path root_;
  std::string camera_chunk_name_;
  uint64_t camera_chunk_size_ = 0;
  uint32_t camera_chunk_index_ = 0;
  std::string lidar_chunk_name_;
  uint64_t lidar_chunk_size_ = 0;
  uint32_t lidar_chunk_index_ = 0;
  std::array<uint64_t, 2> imu_counts_{};
  std::array<uint64_t, 4> image_counts_{};
  uint64_t lidar_batch_count_ = 0;
  uint64_t lidar_point_count_ = 0;
  uint64_t dropped_lidar_batches_ = 0;
  uint64_t dropped_lidar_points_ = 0;
  uint64_t lidar_imu_sample_count_ = 0;
  uint64_t rover_rtcm_batch_count_ = 0;
  uint64_t rover_rtcm_byte_count_ = 0;
  uint64_t rover_rtcm_agent_dropped_bytes_ = 0;
  uint64_t base_rtcm_batch_count_ = 0;
  uint64_t base_rtcm_byte_count_ = 0;
  uint64_t time_sync_sample_count_ = 0;
  uint64_t time_sync_transition_count_ = 0;
  TimeSyncProvider last_time_sync_provider_ = TimeSyncProvider::Unsynced;
  bool have_last_time_sync_provider_ = false;
  std::array<uint64_t, 2> unsynced_imu_samples_dropped_{};
  uint64_t unsynced_camera_frame_sets_dropped_ = 0;
  uint64_t unsynced_lidar_batches_dropped_ = 0;
  uint64_t unsynced_lidar_points_dropped_ = 0;
  uint64_t unsynced_lidar_imu_samples_dropped_ = 0;
  uint64_t start_unix_us_ = 0;
  std::chrono::steady_clock::time_point start_steady_time_{};
  uint64_t dropped_frame_sets_ = 0;
  uint64_t partial_frame_sets_ = 0;
  uint64_t queued_payload_bytes_ = 0;
  std::atomic<bool> active_{false};
  std::atomic<DatasetRecordingMode> mode_{DatasetRecordingMode::Full};
  std::atomic<bool> record_lidar_streams_{false};
  DatasetTimestampDomain timestamp_domain_ =
      DatasetTimestampDomain::SensorBoardBoot;
  bool session_open_ = false;
  bool stop_writer_ = false;
  bool write_failed_ = false;
  std::string write_error_;
};

class ImuPlotWidget : public QWidget {
 public:
  explicit ImuPlotWidget(QWidget* parent = nullptr,
                         const QString& object_name_prefix = QString())
      : QWidget(parent) {
    setMinimumHeight(280);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setObjectName(
        object_name_prefix.isEmpty()
            ? QStringLiteral("imuPlotSplitter")
            : object_name_prefix + QStringLiteral("PlotSplitter"));
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(8);
    createPanel(&accel_panel_, uiText("Acceleration XYZ (g)", "加速度 XYZ (g)"),
                uiText("Acceleration (g)", "加速度 (g)"), 1.2);
    createPanel(&gyro_panel_, uiText("Gyroscope XYZ (", "角速度 XYZ (") +
                                  QChar(0x00b0) + QStringLiteral("/s)"),
                uiText("Angular rate (", "角速度 (") + QChar(0x00b0) +
                    QStringLiteral("/s)"),
                10.0);
    const QString prefix = object_name_prefix.isEmpty()
        ? QStringLiteral("imu")
        : object_name_prefix;
    accel_panel_.view->setObjectName(
        prefix + QStringLiteral("AccelerationPlot"));
    gyro_panel_.view->setObjectName(
        prefix + QStringLiteral("GyroscopePlot"));
    accel_panel_.title_label->setObjectName(
        prefix + QStringLiteral("AccelerationTitle"));
    gyro_panel_.title_label->setObjectName(
        prefix + QStringLiteral("GyroscopeTitle"));
    accel_panel_.legend_label->setObjectName(
        prefix + QStringLiteral("AccelerationLegend"));
    gyro_panel_.legend_label->setObjectName(
        prefix + QStringLiteral("GyroscopeLegend"));
    updateUnitAppearance();
    splitter->addWidget(accel_panel_.container);
    splitter->addWidget(gyro_panel_.container);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({1, 1});
    layout->addWidget(splitter, 1);

    refresh_timer_ = new QTimer(this);
    refresh_timer_->setInterval(
        static_cast<int>(kImuPlotRefreshPeriod.count()));
    refresh_timer_->setTimerType(Qt::PreciseTimer);
    connect(refresh_timer_, &QTimer::timeout, this, [this]() {
      if (!active_ || !dirty_ || !isVisible()) return;
      refreshCharts();
    });
  }

  void setSensor(int sensor) {
    if (sensor < 0 || sensor >= static_cast<int>(series_.size())) return;
    selected_sensor_ = sensor;
    dirty_ = true;
    if (active_) refreshCharts();
  }

  void setUnits(AccelerationUnit acceleration_unit,
                AngularVelocityUnit angular_velocity_unit) {
    if (acceleration_unit_ == acceleration_unit &&
        angular_velocity_unit_ == angular_velocity_unit) {
      return;
    }
    acceleration_unit_ = acceleration_unit;
    angular_velocity_unit_ = angular_velocity_unit;
    updateUnitAppearance();
    resetPanelView(&accel_panel_, true);
    resetPanelView(&gyro_panel_, false);
    dirty_ = true;
    if (active_) refreshCharts();
  }

  void setActive(bool active) {
    if (active_ == active) return;
    active_ = active;
    if (active_) {
      refresh_timer_->start();
      refreshCharts();
    } else {
      refresh_timer_->stop();
    }
  }

  void clear() {
    for (auto& samples : series_) samples.clear();
    dirty_ = true;
    if (active_) refreshCharts();
  }

  void appendSample(
      const prism::ImuSample& sample,
      std::chrono::steady_clock::time_point received_at) {
    if (sample.sensor_id >= series_.size()) return;
    auto& samples = series_[sample.sensor_id];
    PlotSample point;
    point.time_s = std::chrono::duration<double>(
        received_at.time_since_epoch()).count();
    for (size_t axis = 0; axis < 3; ++axis) {
      point.accel_mg[axis] = static_cast<double>(sample.accel_mg[axis]);
      point.gyro_mdps[axis] = static_cast<double>(sample.gyro_mdps[axis]);
    }
    samples.push_back(point);
    while (!samples.empty() &&
           (samples.size() > kMaximumRetainedSamples ||
            point.time_s - samples.front().time_s >
                kRetentionWindowSeconds)) {
      samples.pop_front();
    }
    if (static_cast<int>(sample.sensor_id) == selected_sensor_) dirty_ = true;
  }

  size_t sampleCount(int sensor) const noexcept {
    if (sensor < 0 || sensor >= static_cast<int>(series_.size())) return 0u;
    return series_[static_cast<size_t>(sensor)].size();
  }

  double sampleSpanSeconds(int sensor) const noexcept {
    if (sensor < 0 || sensor >= static_cast<int>(series_.size())) return 0.0;
    const auto& samples = series_[static_cast<size_t>(sensor)];
    if (samples.size() < 2u) return 0.0;
    return samples.back().time_s - samples.front().time_s;
  }

 private:
  static constexpr double kVisibleWindowSeconds = 10.0;
  static constexpr double kRetentionWindowSeconds = 15.0;
  static constexpr size_t kMaximumRetainedSamples = 30000u;
  static constexpr size_t kMaximumRenderedPointsPerSeries = 2400u;

  struct PlotSample {
    double time_s = 0.0;
    std::array<double, 3> accel_mg{};
    std::array<double, 3> gyro_mdps{};
  };

  struct ChartPanel {
    QWidget* container = nullptr;
    QLabel* title_label = nullptr;
    QLabel* legend_label = nullptr;
    prism_viewer::ui::ImuTraceView* view = nullptr;
    double initial_scale = 1.0;
    double minimum_span = 0.01;
    bool manual_view = false;
  };

  void createPanel(ChartPanel* panel, const QString& title,
                   const QString& y_title, double initial_scale) {
    panel->container = new QWidget(this);
    panel->container->setSizePolicy(
        QSizePolicy::Ignored, QSizePolicy::Expanding);
    auto* panel_layout = new QVBoxLayout(panel->container);
    panel_layout->setContentsMargins(0, 0, 0, 0);
    panel_layout->setSpacing(0);
    auto* header = new QWidget(panel->container);
    auto* header_layout = new QHBoxLayout(header);
    header_layout->setContentsMargins(12, 3, 12, 1);
    header_layout->setSpacing(8);
    auto* title_balance = new QWidget(header);
    title_balance->setFixedWidth(108);
    panel->title_label = new QLabel(title, header);
    panel->title_label->setAlignment(Qt::AlignCenter);
    panel->title_label->setSizePolicy(
        QSizePolicy::Expanding, QSizePolicy::Fixed);
    panel->legend_label = new QLabel(
        QStringLiteral(
            "<span style='color:#d92d20'>■</span> X&nbsp;&nbsp;"
            "<span style='color:#12b76a'>■</span> Y&nbsp;&nbsp;"
            "<span style='color:#1570ef'>■</span> Z"),
        header);
    panel->legend_label->setTextFormat(Qt::RichText);
    panel->legend_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    panel->legend_label->setFixedWidth(108);
    header_layout->addWidget(title_balance);
    header_layout->addWidget(panel->title_label, 1);
    header_layout->addWidget(panel->legend_label);
    panel_layout->addWidget(header);

    panel->initial_scale = initial_scale;
    auto* interactive_view =
        new prism_viewer::ui::ImuTraceView(panel->container);
    panel->view = interactive_view;
    panel->view->setXRange(-kVisibleWindowSeconds, 0.0);
    panel->view->setYRange(-initial_scale, initial_scale);
    panel->view->setXTitle(uiText("Time to now", "距当前时间"));
    panel->view->setYTitle(y_title);
    interactive_view->setToolTip(uiText(
        "Drag a rectangle or use the mouse wheel to zoom; double-click to "
        "reset.",
        "拖动框选或使用鼠标滚轮缩放；双击恢复。"));
    interactive_view->on_zoom_changed = [panel]() {
      panel->manual_view = true;
    };
    interactive_view->on_zoom_reset = [this, panel]() {
      resetPanelView(panel, panel == &accel_panel_);
      dirty_ = true;
    };
    panel->view->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    panel->view->setMinimumSize(0, 196);
    panel_layout->addWidget(panel->view, 1);
  }

  void resetPanelView(ChartPanel* panel, bool acceleration) {
    panel->view->resetZoom();
    panel->manual_view = false;
    panel->view->setXRange(-kVisibleWindowSeconds, 0.0);
    refreshPanel(panel, acceleration);
  }

  void updateUnitAppearance() {
    const QString acceleration_unit = accelerationUnitText(acceleration_unit_);
    accel_panel_.title_label->setText(
        uiText("Acceleration XYZ (%1)", "加速度 XYZ (%1)")
            .arg(acceleration_unit));
    accel_panel_.view->setYTitle(
        uiText("Acceleration (%1)", "加速度 (%1)")
            .arg(acceleration_unit));
    accel_panel_.initial_scale = std::abs(convertAcceleration(
        1200.0, AccelerationUnit::MilliGravity, acceleration_unit_));
    accel_panel_.minimum_span = std::abs(convertAcceleration(
        2.0, AccelerationUnit::MilliGravity, acceleration_unit_));
    switch (acceleration_unit_) {
      case AccelerationUnit::MilliGravity:
        accel_panel_.view->setYDecimals(1);
        break;
      case AccelerationUnit::Gravity:
        accel_panel_.view->setYDecimals(4);
        break;
      case AccelerationUnit::MetresPerSecondSquared:
        accel_panel_.view->setYDecimals(3);
        break;
    }

    const QString angular_velocity_unit =
        angularVelocityUnitText(angular_velocity_unit_);
    gyro_panel_.title_label->setText(
        uiText("Gyroscope XYZ (%1)", "角速度 XYZ (%1)")
            .arg(angular_velocity_unit));
    gyro_panel_.view->setYTitle(
        uiText("Angular rate (%1)", "角速度 (%1)")
            .arg(angular_velocity_unit));
    gyro_panel_.initial_scale = std::abs(convertAngularVelocity(
        10000.0, AngularVelocityUnit::MilliDegreesPerSecond,
        angular_velocity_unit_));
    gyro_panel_.minimum_span = std::abs(convertAngularVelocity(
        20.0, AngularVelocityUnit::MilliDegreesPerSecond,
        angular_velocity_unit_));
    if (angular_velocity_unit_ ==
        AngularVelocityUnit::MilliDegreesPerSecond) {
      gyro_panel_.view->setYDecimals(0);
    } else if (angular_velocity_unit_ ==
               AngularVelocityUnit::RadiansPerSecond) {
      gyro_panel_.view->setYDecimals(5);
    } else {
      gyro_panel_.view->setYDecimals(3);
    }
  }

  void refreshPanel(ChartPanel* panel, bool acceleration) {
    const auto& samples = series_[selected_sensor_];
    const double end_time = samples.empty() ? 0.0 : samples.back().time_s;
    size_t first_visible = 0u;
    while (first_visible < samples.size() &&
           samples[first_visible].time_s - end_time <
               -kVisibleWindowSeconds) {
      ++first_visible;
    }
    const size_t visible_count = samples.size() - first_visible;
    // Two extrema per screen column preserve short spikes without repeatedly
    // rasterizing thousands of subpixel segments on a narrow plot.
    const size_t render_limit = std::clamp<size_t>(
        size_t(std::max(32, panel->view->width())) * 2, 64, kMaximumRenderedPointsPerSeries);
    bool have_visible_value = false;
    double visible_min = 0.0;
    double visible_max = 0.0;
    for (size_t axis = 0; axis < 3u; ++axis) {
      QList<QPointF> points;
      points.reserve(static_cast<qsizetype>(std::min(
          visible_count, render_limit)));
      auto value_at = [&](size_t index) {
        const PlotSample& point = samples[index];
        return acceleration
            ? convertAcceleration(point.accel_mg[axis],
                                  AccelerationUnit::MilliGravity,
                                  acceleration_unit_)
            : convertAngularVelocity(
                  point.gyro_mdps[axis],
                  AngularVelocityUnit::MilliDegreesPerSecond,
                  angular_velocity_unit_);
      };
      auto track_value = [&](double value) {
        if (!have_visible_value) {
          visible_min = value;
          visible_max = value;
          have_visible_value = true;
        } else {
          visible_min = std::min(visible_min, value);
          visible_max = std::max(visible_max, value);
        }
      };
      auto append_point = [&](size_t index, double value) {
        points.append(QPointF(samples[index].time_s - end_time, value));
      };

      if (visible_count <= render_limit) {
        for (size_t index = first_visible; index < samples.size(); ++index) {
          const double value = value_at(index);
          track_value(value);
          append_point(index, value);
        }
      } else {
        // Keep a min/max envelope per time bucket. This covers the full
        // 10-second window without sending every ~800 Hz sample to the painter,
        // while retaining short spikes that a simple stride could miss.
        const size_t bucket_count =
            std::max<size_t>(1u,
                render_limit / 2u);
        for (size_t bucket = 0u; bucket < bucket_count; ++bucket) {
          const size_t begin = first_visible +
              bucket * visible_count / bucket_count;
          const size_t end = first_visible +
              (bucket + 1u) * visible_count / bucket_count;
          if (begin >= end) continue;
          size_t minimum_index = begin;
          size_t maximum_index = begin;
          double minimum_value = value_at(begin);
          double maximum_value = minimum_value;
          track_value(minimum_value);
          for (size_t index = begin + 1u; index < end; ++index) {
            const double value = value_at(index);
            track_value(value);
            if (value < minimum_value) {
              minimum_value = value;
              minimum_index = index;
            }
            if (value > maximum_value) {
              maximum_value = value;
              maximum_index = index;
            }
          }
          if (minimum_index == maximum_index) {
            append_point(minimum_index, minimum_value);
          } else if (minimum_index < maximum_index) {
            append_point(minimum_index, minimum_value);
            append_point(maximum_index, maximum_value);
          } else {
            append_point(maximum_index, maximum_value);
            append_point(minimum_index, minimum_value);
          }
        }
      }
      panel->view->setSeries(axis, points);
    }
    if (panel->manual_view) return;
    if (!have_visible_value) {
      panel->view->setYRange(-panel->initial_scale, panel->initial_scale);
      return;
    }

    // Use the extrema of exactly the samples currently visible on the chart.
    // Only widen a constant-value range enough to keep the axis range valid.
    const double minimum_span = panel->minimum_span;
    if (visible_max - visible_min < minimum_span) {
      const double center = (visible_min + visible_max) * 0.5;
      visible_min = center - minimum_span * 0.5;
      visible_max = center + minimum_span * 0.5;
    }
    panel->view->setYRange(visible_min, visible_max);
  }

  void refreshCharts() {
    refreshPanel(&accel_panel_, true);
    refreshPanel(&gyro_panel_, false);
    dirty_ = false;
  }

  std::array<std::deque<PlotSample>, 2> series_;
  ChartPanel accel_panel_;
  ChartPanel gyro_panel_;
  QTimer* refresh_timer_ = nullptr;
  AccelerationUnit acceleration_unit_ =
      prism_viewer::imu_units::kDefaultAccelerationUnit;
  AngularVelocityUnit angular_velocity_unit_ =
      prism_viewer::imu_units::kDefaultAngularVelocityUnit;
  int selected_sensor_ = 0;
  bool active_ = false;
  bool dirty_ = true;
};

WifiHotspotViewState toWifiHotspotViewState(
    const prism::WifiHotspotStatus& status) {
  WifiHotspotViewState view;
  view.present = status.present;
  view.enabled = status.enabled;
  view.running = status.running;
  view.ap_running = status.ap_running;
  view.dhcp_running = status.dhcp_running;
  view.persisted = status.persisted;
  view.error_code = status.error_code;
  view.interface_name = toQString(status.interface_name);
  view.ssid = toQString(status.ssid);
  view.address = toQString(status.address);
  view.error = toQString(status.error);
  return view;
}

QString cameraGainText(uint32_t gain_x1024, bool metadata_valid) {
  // Zero is an unavailable metadata field, not a measured 0x gain.
  if (!metadata_valid || gain_x1024 == 0u) return QStringLiteral("—");
  QString value = QString::number(gain_x1024 / 1024.0, 'f', 5);
  while (value.endsWith(QLatin1Char('0'))) value.chop(1);
  if (value.endsWith(QLatin1Char('.'))) value.chop(1);
  return value + QStringLiteral("×");
}

QString profileFrameText(const std::optional<prism_viewer::ProfileFrameMetadata>& frame) {
  if (!frame) return uiText("Frame metadata unavailable", "帧元数据不可用");
  const auto& m = *frame;
  QStringList fields;
  if (m.trigger_sequence) fields << uiText("Group %1","组帧号 %1").arg(m.trigger_sequence);
  fields << uiText("Source frame %1","源帧号 %1").arg(m.source_frame)
         << prism_viewer::ui::rawTimingDescription(m.timing_mode,m.timestamp_us,
                                                   uiText("en","zh")==QStringLiteral("zh"))
         << uiText("Exposure %1 μs","曝光 %1 μs").arg(m.exposure_us ? QString::number(m.exposure_us) : QStringLiteral("—"))
         << uiText("Gain %1","增益 %1").arg(cameraGainText(m.gain_x1024,true));
  return fields.join(QStringLiteral(" · "));
}

class CameraStatsLabel final : public QLabel {
 public:
  using QLabel::QLabel;
  void setStats(const QString& text) {
    if (!styleSheet().isEmpty()) setStyleSheet(QString());
    if (!toolTip().isEmpty()) setToolTip(QString());
    setText(text);
    fitWrappedText();
  }
 protected:
  void resizeEvent(QResizeEvent* event) override {
    QLabel::resizeEvent(event);
    fitWrappedText();
  }
 private:
  bool fitting_ = false;
  void fitWrappedText() {
    // Qt 5 can under-allocate wrapped labels inside a nested splitter/grid.
    // Reserve the actual text height at the assigned width, not a fixed row count.
    if (fitting_) return;
    fitting_ = true;
    setMinimumHeight(0);
    const int needed = heightForWidth(width());
    if (needed > 0) setMinimumHeight(needed);
    fitting_ = false;
  }
};

class MainWindow : public QMainWindow {
 public:
  MainWindow() {
    setWindowTitle(QStringLiteral("Prism Viewer %1")
                       .arg(QCoreApplication::applicationVersion()));
    setWindowIcon(QIcon(QStringLiteral(":/branding/prism-mark.png")));
    resize(1480, 940);

    auto* central = new QWidget(this);
    central->setObjectName(QStringLiteral("appRoot"));
    auto* root = new QVBoxLayout(central);
    root->setContentsMargins(14, 14, 14, 12);
    root->setSpacing(12);

    central->setStyleSheet(QStringLiteral(
        "QWidget { color: #182230; font-size: 10pt; }"
        "QWidget#appRoot { background: #f5f7fb; }"
        "QFrame#headerCard { background: #ffffff; border: 1px solid #e1e7ef;"
        "                    border-radius: 12px; }"
        "QGroupBox { background: #ffffff; border: 1px solid #dfe6ef; border-radius: 10px;"
        "            margin-top: 14px; padding: 11px; font-weight: 600; }"
        "QGroupBox::title { subcontrol-origin: margin; left: 12px; padding: 0 5px;"
        "                   color: #52637a; }"
        "QPushButton { background: #ffffff; border: 1px solid #c9d4e2; border-radius: 7px;"
        "              padding: 7px 13px; }"
        "QPushButton:hover { background: #edf4ff; border-color: #7ba7e7; }"
        "QPushButton:pressed { background: #dbeafe; }"
        "QComboBox, QAbstractSpinBox, QLineEdit { background: #ffffff;"
        "                       color: #182230; border: 1px solid #c9d4e2;"
        "                       border-radius: 7px; padding: 6px 9px;"
        "                       selection-background-color: #1557d2;"
        "                       selection-color: #ffffff; }"
        "QComboBox:focus, QAbstractSpinBox:focus, QLineEdit:focus {"
        "                       border-color: #4b83d1; }"
        "QTabWidget::pane { background: #f5f7fb; border: 1px solid #dfe6ef;"
        "                   border-radius: 9px; top: -1px; }"
        "QTabBar::tab { background: #e9eef5; color: #52637a; padding: 8px 16px;"
        "               margin-right: 3px; border-top-left-radius: 7px;"
        "               border-top-right-radius: 7px; font-weight: 600; }"
        "QTabBar::tab:selected { background: #ffffff; color: #1557d2; }"
        "QTabBar::tab:hover:!selected { background: #dfe7f2; }"
        "QPushButton#imuSelectButton { min-width: 72px; padding: 6px 14px;"
        "                              background: #ffffff; color: #344054;"
        "                              border: 1px solid #b8c7da; font-weight: 600; }"
        "QPushButton#imuSelectButton:checked { background: #1557d2; color: #ffffff;"
        "                                      border-color: #1557d2; }"
        "QPushButton#imuSelectButton:checked:hover { background: #124bb5; }"
        "QPushButton#startButton { background: #1557d2; color: white; border-color: #1557d2;"
        "                          font-weight: 600; }"
        "QPushButton#stopButton { background: #b42318; color: white; border-color: #b42318;"
        "                         font-weight: 600; }"
        "QPushButton:disabled, QPushButton#startButton:disabled,"
        "QPushButton#stopButton:disabled, QPushButton#imuSelectButton:disabled {"
        "  background: #e4e7ec; color: #98a2b3; border-color: #d0d5dd; }"
        "QComboBox:disabled, QAbstractSpinBox:disabled, QLineEdit:disabled {"
        "  background: #e4e7ec; color: #98a2b3; border-color: #d0d5dd; }"
        "QHeaderView { background: #f5f7fb; }"
        "QHeaderView::section, QTableCornerButton::section {"
        "  background: #e9eef5; color: #24364d; border: 0;"
        "  border-right: 1px solid #c9d4e2;"
        "  border-bottom: 1px solid #c9d4e2; padding: 6px 8px;"
        "  font-weight: 600; }"
        "QPlainTextEdit, QTableWidget { background: #ffffff; border: 1px solid #d9e2ef;"
        "  alternate-background-color: #f7f9fc; gridline-color: #d9e2ef;"
        "  selection-background-color: #dbeafe; selection-color: #182230;"
        "  border-radius: 7px; }"
        "QFrame#cameraTile { background: #ffffff; border: 1px solid #dfe6ef;"
        "                    border-radius: 10px; }"
        "QFrame#cameraTile:hover { border-color: #93b4df; }"
        "QFrame#cameraTile QLabel { background: transparent; }"
        "QLabel#cameraCaption { color: #24364d; font-weight: 700; font-size: 10.5pt; }"
        "QLabel#cameraStats { color: #607089; font-size: 9pt; }"
        "QLabel#cameraImage { background: #080d16; color: #a8b4c5;"
        "                     border: 1px solid #202b3c; border-radius: 7px; }"
        "QSplitter::handle { background: #e4e9f0; width: 8px; }"));

    auto* header_card = new QFrame(central);
    header_card->setObjectName(QStringLiteral("headerCard"));
    auto* header_layout = new QVBoxLayout(header_card);
    header_layout->setContentsMargins(16, 12, 16, 12);
    header_layout->setSpacing(9);
    auto* header = new QHBoxLayout();
    auto* brand_mark = new QLabel(header_card);
    brand_mark->setFixedSize(52, 52);
    brand_mark->setAlignment(Qt::AlignCenter);
    brand_mark->setPixmap(
        QPixmap(QStringLiteral(":/branding/prism-mark.png"))
            .scaled(48, 48, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    brand_mark->setToolTip(QStringLiteral("Prism"));
    header->addWidget(brand_mark, 0, Qt::AlignVCenter);
    auto* title_stack = new QVBoxLayout();
    auto* title = new QLabel(QStringLiteral("Prism Viewer"), header_card);
    title->setStyleSheet(QStringLiteral(
        "font-size: 21pt; font-weight: 750; color: #101828;"));
    auto* subtitle = new QLabel(
        profilePreviewEnabled()?
        uiText("Independent camera preview and original lossless RAW8 recording",
               "独立相机预览与原始无损 RAW8 录制"):
        uiText("USB / Wi-Fi / Ethernet camera preview, metadata, and IMU monitor",
               "USB / Wi-Fi / 有线网口相机预览、元数据和 IMU 监视器"),
        header_card);
    subtitle->setStyleSheet(QStringLiteral("color: #667085;"));
    title_stack->addWidget(title);
    title_stack->addWidget(subtitle);
    header->addLayout(title_stack);
    header->addStretch(1);

    auto* device_label = new QLabel(uiText("Device", "设备"), header_card);
    device_label->setStyleSheet(QStringLiteral(
        "color: #52637a; font-weight: 600;"));
    header->addWidget(device_label);
    device_selector_ = new QComboBox(header_card);
    device_selector_->setMinimumWidth(250);
    device_selector_->setToolTip(
        uiText("Select a Prism USB serial number", "选择 Prism USB 序列号"));
    refresh_devices_button_ = new QPushButton(uiText("Refresh", "刷新"), header_card);
    open_device_button_ = new QPushButton(uiText("Open Device", "打开设备"), header_card);
    open_network_button_ = new QPushButton(uiText("Network...", "网络连接..."), header_card);
    open_network_button_->setObjectName(QStringLiteral("openNetworkButton"));
    connect(open_network_button_, &QPushButton::clicked, this, [this] { openNetworkDialog(); });
    close_device_button_ = new QPushButton(uiText("Close Device", "关闭设备"), header_card);
    start_button_ = new QPushButton(uiText("Start Capture", "开始采集"), header_card);
    stop_button_ = new QPushButton(uiText("Stop", "停止"), header_card);
    imu_record_start_button_ = new QPushButton(
        uiText("Record...", "录制..."), header_card);
    auto* recording_menu = new QMenu(imu_record_start_button_);
    auto* record_full_dataset_action = recording_menu->addAction(
        uiText("Full Dataset (Cameras + Onboard IMUs + enabled LiDAR)...",
               "完整数据集（相机 + 板载 IMU + 已启用雷达）..."));
    auto* record_imu_only_action = recording_menu->addAction(
        uiText("IMU Only (Onboard + enabled LiDAR IMU)...",
               "仅录制 IMU（板载 + 已启用雷达 IMU）..."));
    imu_record_start_button_->setMenu(recording_menu);
    imu_record_start_button_->setToolTip(
        uiText("Full mode records cameras and onboard IMU0/IMU1, plus LiDAR "
               "points and LiDAR IMU when LiDAR is enabled. IMU-only mode "
               "records onboard IMU0/IMU1 and the enabled LiDAR IMU as "
               "separate streams.",
               "完整模式录制相机和板载 IMU0/IMU1；启用雷达时还会录制雷达"
               "点云和雷达 IMU。仅 IMU 模式分别录制板载 IMU0/IMU1 与已启用"
               "的雷达 IMU。"));
    connect(record_full_dataset_action, &QAction::triggered, this, [this]() {
      startImuRecording(DatasetRecordingMode::Full);
    });
    connect(record_imu_only_action, &QAction::triggered, this, [this]() {
      startImuRecording(DatasetRecordingMode::ImuOnly);
    });
    imu_record_stop_button_ = new QPushButton(
        uiText("Stop Recording", "停止录制"), header_card);
    host_time_sync_button_ = new QPushButton(
        uiText("Set Device Time", "校准设备时间"), header_card);
    system_upgrade_button_ = new QPushButton(
        uiText("Upgrade System", "系统升级"), header_card);
    log_button_ = new QPushButton(uiText("Open Log", "打开日志"), header_card);
    language_selector_ = new QComboBox(header_card);
    language_selector_->addItem(QString::fromUtf8(u8"中文"), QStringLiteral("zh_CN"));
    language_selector_->addItem(QStringLiteral("English"), QStringLiteral("en"));
    language_selector_->setCurrentIndex(
        prism_viewer::common::chineseUi() ? 0 : 1);
    language_selector_->setToolTip(
        uiText("Change display language (the viewer restarts once)",
               "切换显示语言（Viewer 会自动重启一次）"));
    start_button_->setObjectName(QStringLiteral("startButton"));
    stop_button_->setObjectName(QStringLiteral("stopButton"));
    imu_record_start_button_->setMinimumWidth(130);
    imu_record_stop_button_->setMinimumWidth(130);
    close_device_button_->setEnabled(false);
    start_button_->setEnabled(false);
    stop_button_->setEnabled(false);
    imu_record_start_button_->setEnabled(false);
    imu_record_stop_button_->setEnabled(false);
    host_time_sync_button_->setEnabled(false);
    system_upgrade_button_->setEnabled(false);
    header->addWidget(device_selector_);
    header->addWidget(refresh_devices_button_);
    header->addWidget(open_device_button_);
    header->addWidget(open_network_button_);
    header->addWidget(close_device_button_);
    header_layout->addLayout(header);

    auto* actions = new QHBoxLayout();
    actions->setSpacing(8);
    actions->addWidget(start_button_);
    actions->addWidget(stop_button_);
    actions->addSpacing(8);
    actions->addWidget(imu_record_start_button_);
    actions->addWidget(imu_record_stop_button_);
    actions->addStretch(1);
    actions->addWidget(host_time_sync_button_);
    actions->addWidget(system_upgrade_button_);
    actions->addWidget(log_button_);
    auto* viewer_update=new QPushButton(uiText("Viewer Update", "Viewer 更新"),header_card);
    actions->addWidget(viewer_update);
    connect(viewer_update,&QPushButton::clicked,this,[this]{
      if(viewer_update_dialog_){viewer_update_dialog_->raise();viewer_update_dialog_->activateWindow();return;}
      auto* dialog=new prism_viewer::ui::ViewerUpdateDialog(this,[this]{
        return !client_.isOpen()&&!worker_running_&&!dataset_recorder_.isActive()&&!rawRecordingActive()&&
          !upgrade_running_&&!wifi_operation_running_&&!time_sync_running_&&!camera_exposure_operation_running_&&
          !camera_encoding_operation_running_&&!lidar_network_operation_running_;
      });
      viewer_update_dialog_=dialog;
      dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->show();
    });
    actions->addWidget(language_selector_);
    header_layout->addLayout(actions);
    root->addWidget(header_card);

    auto* status_strip = new QHBoxLayout();
    status_strip->setSpacing(8);
    status_label_ = new QLabel(uiText("Device closed", "设备已关闭"), central);
    status_label_->setWordWrap(true);
    status_label_->setStyleSheet(QStringLiteral(
        "background: #ffffff; border: 1px solid #d9e2ef; border-radius: 6px;"
        "padding: 8px 10px; color: #344054;"));
    status_strip->addWidget(status_label_, 2);

    time_sync_label_ = new QLabel(
        uiText("Time sync: waiting for DeviceInfo", "时间同步：等待 DeviceInfo"), central);
    time_sync_label_->setWordWrap(true);
    time_sync_label_->setStyleSheet(QStringLiteral(
        "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
        "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
    status_strip->addWidget(time_sync_label_, 1);

    host_time_sync_label_ = new QLabel(
        uiText("Host/device clock: not measured",
               "主机/设备时钟：尚未测量"),
        central);
    host_time_sync_label_->setWordWrap(true);
    host_time_sync_label_->setStyleSheet(QStringLiteral(
        "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
        "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
    status_strip->addWidget(host_time_sync_label_, 1);
    root->addLayout(status_strip);

    tabs_ = new QTabWidget(central);
    tabs_->setObjectName(QStringLiteral("mainTabs"));
    // QTabWidget normally contributes the maximum minimum-size hint of every
    // page to its parent. The LiDAR controls and point-cloud canvas can then
    // make the main window taller than the Linux desktop work area even while
    // another tab is selected. The window manager marks such a window as
    // maximized but cannot shrink it to the work area. Let the root layout
    // treat the tab viewport as shrinkable; each active page still receives
    // all available space and its own layouts remain intact.
    tabs_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);

    device_info_panel_ = new DeviceInfoPanel(tabs_);
    tabs_->addTab(device_info_panel_, uiText("Device Info", "设备信息"));

    camera_page_ = new QWidget(tabs_);
    auto* camera_layout = new QVBoxLayout(camera_page_);
    camera_layout->setContentsMargins(8, 8, 8, 8);
    camera_layout->setSpacing(10);
    tabs_->addTab(camera_page_, uiText("Camera", "相机"));

    auto* camera_splitter = new QSplitter(Qt::Horizontal, camera_page_);
    camera_splitter->setChildrenCollapsible(false);
    camera_splitter->setHandleWidth(8);
    camera_layout->addWidget(camera_splitter, 1);

    imu_page_ = new QWidget(tabs_);
    imu_page_->setObjectName(QStringLiteral("imuPage"));
    auto* imu_page_layout = new QVBoxLayout(imu_page_);
    imu_page_layout->setContentsMargins(8, 8, 8, 8);
    imu_page_layout->setSpacing(10);
    tabs_->addTab(imu_page_, QStringLiteral("IMU"));

    lidar_page_ = new QWidget(tabs_);
    lidar_page_->setObjectName(QStringLiteral("lidarPage"));
    auto* lidar_layout = new QVBoxLayout(lidar_page_);
    lidar_layout->setContentsMargins(8, 8, 8, 8);
    lidar_layout->setSpacing(0);
    tabs_->addTab(lidar_page_, QStringLiteral("LiDAR"));

    auto* lidar_splitter = new QSplitter(Qt::Horizontal, lidar_page_);
    lidar_splitter->setObjectName(QStringLiteral("lidarMainSplitter"));
    lidar_splitter->setChildrenCollapsible(false);
    lidar_splitter->setHandleWidth(8);
    lidar_layout->addWidget(lidar_splitter, 1);

    auto* lidar_sidebar = new QWidget(lidar_splitter);
    lidar_sidebar->setObjectName(QStringLiteral("lidarControlSidebar"));
    lidar_sidebar->setMinimumWidth(300);
    lidar_sidebar->setMaximumWidth(440);
    lidar_sidebar->setSizePolicy(
        QSizePolicy::Preferred, QSizePolicy::Expanding);
    auto* lidar_sidebar_layout = new QVBoxLayout(lidar_sidebar);
    lidar_sidebar_layout->setContentsMargins(0, 0, 0, 0);
    lidar_sidebar_layout->setSpacing(10);
    auto* lidar_tools = new QTabWidget(lidar_sidebar);
    lidar_tools->setObjectName(QStringLiteral("lidarControlTabs"));
    lidar_tools->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    lidar_tools->setUsesScrollButtons(true);
    lidar_sidebar_layout->addWidget(lidar_tools);
    const auto make_lidar_tool_page = [&](const QString& name,
                                          const QString& title) {
      auto* scroll = new QScrollArea(lidar_tools);
      scroll->setObjectName(name);
      scroll->setWidgetResizable(true);
      scroll->setFrameShape(QFrame::NoFrame);
      scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
      auto* content = new QWidget(scroll);
      auto* layout = new QVBoxLayout(content);
      layout->setContentsMargins(4, 8, 4, 4);
      layout->setSpacing(8);
      scroll->setWidget(content);
      lidar_tools->addTab(scroll, title);
      return layout;
    };
    auto* lidar_view_layout = make_lidar_tool_page(
        QStringLiteral("lidarViewScroll"), uiText("View", "显示"));
    auto* lidar_network_layout = make_lidar_tool_page(
        QStringLiteral("lidarNetworkScroll"), uiText("Network", "网络"));
    auto* lidar_power_layout = make_lidar_tool_page(
        QStringLiteral("lidarPowerScroll"), uiText("Hardware", "硬件控制"));

    auto* lidar_controls = new QGroupBox(
        uiText("LiDAR point cloud", "LiDAR 点云"), lidar_sidebar);
    auto* lidar_controls_layout = new QVBoxLayout(lidar_controls);
    lidar_controls_layout->setSpacing(8);
    lidar_enabled_checkbox_ = new QCheckBox(
        uiText("Include LiDAR in capture", "采集时启用雷达"),
        lidar_controls);
    lidar_model_selector_ = new QComboBox(lidar_controls);
    lidar_model_selector_->addItem(
        uiText("Select model...", "请选择雷达型号……"),
        static_cast<int>(prism::LidarModel::None));
    lidar_model_selector_->addItem(
        QStringLiteral("Mid-360"),
        static_cast<int>(prism::LidarModel::Mid360));
    lidar_model_selector_->addItem(
        QStringLiteral("Mid-360S"),
        static_cast<int>(prism::LidarModel::Mid360S));
    lidar_model_selector_->addItem(
        QStringLiteral("Hesai PandarXT-32"),
        static_cast<int>(prism::LidarModel::Xt32));
    lidar_model_selector_->addItem(QStringLiteral("Mid-360L"), static_cast<int>(prism::LidarModel::Mid360L));
    lidar_model_selector_->setCurrentIndex(0);
    lidar_model_selector_->setEnabled(false);
    lidar_model_selector_->setSizePolicy(
        QSizePolicy::Expanding, QSizePolicy::Fixed);
    lidar_model_selector_->setToolTip(uiText(
        "Select the exact model. XT32 requires its calibration CSV on RK, "
        "and unicast UDP output to the RK IP (port 2368 by default). "
        "Start/stop controls reception, not the motor. XT32M2X is not supported.",
        "必须选择准确型号。XT32 需在 RK 安装本机标定 CSV，并将雷达单播 UDP 目标设为 RK IP"
        "（默认端口 2368）。启停仅控制接收，不控制电机；不支持 XT32M2X。"));
    auto* lidar_point_size_label = new QLabel(
        uiText("Point size", "点大小"), lidar_controls);
    lidar_point_size_spin_ = new QSpinBox(lidar_controls);
    lidar_point_size_spin_->setObjectName(
        QStringLiteral("lidarPointSizeSpin"));
    lidar_point_size_spin_->setRange(
        prism_viewer::LidarPointCloudWidget::kMinimumPointSize,
        prism_viewer::LidarPointCloudWidget::kMaximumPointSize);
    lidar_point_size_spin_->setSuffix(QStringLiteral(" px"));
    lidar_point_size_spin_->setToolTip(uiText(
        "Change the live point-cloud rendering size",
        "调整实时点云的渲染点大小"));
    bool saved_lidar_point_size_valid = false;
    const int saved_lidar_point_size_value =
        QSettings(QStringLiteral("DIBULI"), QStringLiteral("PrismViewer"))
            .value(QStringLiteral("lidar/point_size"),
                   prism_viewer::LidarPointCloudWidget::kDefaultPointSize)
            .toInt(&saved_lidar_point_size_valid);
    const int saved_lidar_point_size = saved_lidar_point_size_valid
        ? saved_lidar_point_size_value
        : prism_viewer::LidarPointCloudWidget::kDefaultPointSize;
    lidar_point_size_spin_->setValue(std::clamp(
        saved_lidar_point_size,
        prism_viewer::LidarPointCloudWidget::kMinimumPointSize,
        prism_viewer::LidarPointCloudWidget::kMaximumPointSize));
    auto* lidar_top_view_button = new QPushButton(
        uiText("Top view", "俯视"), lidar_controls);
    lidar_top_view_button->setObjectName(
        QStringLiteral("lidarTopViewButton"));
    lidar_top_view_button->setMinimumWidth(96);
    lidar_top_view_button->setToolTip(uiText(
        "Look straight down at the LiDAR XY plane",
        "垂直俯视雷达 XY 平面"));
    auto* lidar_reset_view_button = new QPushButton(
        uiText("Reset view", "重置视角"), lidar_controls);
    lidar_reset_view_button->setObjectName(
        QStringLiteral("lidarResetViewButton"));
    lidar_reset_view_button->setMinimumWidth(96);
    lidar_reset_view_button->setToolTip(uiText(
        "Restore the default LiDAR view and zoom",
        "恢复默认雷达视角和缩放"));
    lidar_status_label_ = new QLabel(
        uiText("LiDAR disabled", "雷达未启用"), lidar_controls);
    lidar_status_label_->setStyleSheet(QStringLiteral(
        "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
        "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
    lidar_status_label_->setWordWrap(true);
    lidar_controls_layout->addWidget(lidar_enabled_checkbox_);
    auto* lidar_options = new QFormLayout();
    lidar_options->setFieldGrowthPolicy(
        QFormLayout::AllNonFixedFieldsGrow);
    lidar_options->addRow(uiText("Model", "型号"),
                          lidar_model_selector_);
    lidar_options->addRow(lidar_point_size_label,
                          lidar_point_size_spin_);
    lidar_controls_layout->addLayout(lidar_options);
    auto* lidar_view_actions = new QHBoxLayout();
    lidar_view_actions->setSpacing(8);
    lidar_view_actions->addWidget(lidar_top_view_button, 1);
    lidar_view_actions->addWidget(lidar_reset_view_button, 1);
    lidar_controls_layout->addLayout(lidar_view_actions);
    auto* lidar_rotation_button = new QPushButton(lidar_controls);
    lidar_rotation_button->setObjectName(QStringLiteral("lidarRotationButton"));
    lidar_controls_layout->addWidget(lidar_rotation_button);
    lidar_controls_layout->addWidget(lidar_status_label_);
    lidar_view_layout->addWidget(lidar_controls);

    lidar_imu_playback_label_ = new QLabel(
        uiText("Dataset LiDAR IMU: no playback sample",
               "数据集雷达 IMU：尚无回放样本"),
        lidar_sidebar);
    lidar_imu_playback_label_->setObjectName(
        QStringLiteral("lidarImuPlaybackLabel"));
    lidar_imu_playback_label_->setWordWrap(true);
    lidar_imu_playback_label_->setStyleSheet(QStringLiteral(
        "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
        "border-radius: 6px; padding: 7px 10px;"));
    lidar_view_layout->addWidget(lidar_imu_playback_label_);
    lidar_view_layout->addStretch(1);

    auto* lidar_network_group = new QGroupBox(
        uiText("end0 / Mid360 network", "end0 / Mid360 网络"),
        lidar_sidebar);
    auto* lidar_network_root = new QVBoxLayout(lidar_network_group);
    auto* lidar_network_form = new QFormLayout();
    lidar_network_enabled_checkbox_ = new QCheckBox(
        uiText("Enable LiDAR communication", "启用雷达通信"), lidar_network_group);
    lidar_network_enabled_checkbox_->setToolTip(uiText(
        "The end0 interface stays up when communication is disabled.",
        "关闭雷达通信时 end0 仍保持启用。"));
    lidar_network_host_ip_ = new QLineEdit(
        QStringLiteral("192.168.1.5"), lidar_network_group);
    lidar_network_netmask_ = new QLineEdit(
        QStringLiteral("255.255.255.0"), lidar_network_group);
    lidar_network_target_ip_ = new QLineEdit(
        QStringLiteral("192.168.1.3"), lidar_network_group);
    lidar_network_host_ip_->setSizePolicy(
        QSizePolicy::Expanding, QSizePolicy::Fixed);
    lidar_network_netmask_->setSizePolicy(
        QSizePolicy::Expanding, QSizePolicy::Fixed);
    lidar_network_target_ip_->setSizePolicy(
        QSizePolicy::Expanding, QSizePolicy::Fixed);
    lidar_network_form->addRow(QString(), lidar_network_enabled_checkbox_);
    lidar_network_form->addRow(
        uiText("RK end0 IPv4", "RK end0 IPv4"), lidar_network_host_ip_);
    lidar_network_form->addRow(
        uiText("Subnet mask", "子网掩码"), lidar_network_netmask_);
    lidar_network_form->addRow(
        uiText("Mid360 IPv4", "Mid360 IPv4"), lidar_network_target_ip_);
    lidar_network_root->addLayout(lidar_network_form);
    auto* lidar_network_actions = new QGridLayout();
    lidar_network_actions->setHorizontalSpacing(8);
    lidar_network_actions->setVerticalSpacing(8);
    lidar_network_refresh_button_ = new QPushButton(
        uiText("Refresh", "刷新"), lidar_network_group);
    lidar_network_apply_button_ = new QPushButton(
        uiText("Save and apply", "保存并应用"), lidar_network_group);
    lidar_network_discover_button_ = new QPushButton(
        uiText("Find LiDAR", "搜索雷达"), lidar_network_group);
    lidar_network_discover_button_->setObjectName(QStringLiteral("lidarDiscover"));
    lidar_network_discover_button_->hide();
    lidar_network_discover_button_->setEnabled(false);
    lidar_network_discover_button_->setToolTip(uiText(
        "Search end0 for Livox devices without saving changes.",
        "通过设备的 end0 搜索 Livox 雷达，不会自动保存。"));
    lidar_network_discover_button_->setSizePolicy(
        QSizePolicy::Expanding, QSizePolicy::Fixed);
    lidar_network_probe_button_ = new QPushButton(
        uiText("Test connection", "测试连接"), lidar_network_group);
    lidar_network_refresh_button_->setSizePolicy(
        QSizePolicy::Expanding, QSizePolicy::Fixed);
    lidar_network_apply_button_->setSizePolicy(
        QSizePolicy::Expanding, QSizePolicy::Fixed);
    lidar_network_probe_button_->setSizePolicy(
        QSizePolicy::Expanding, QSizePolicy::Fixed);
    lidar_network_actions->addWidget(lidar_network_refresh_button_, 0, 0);
    lidar_network_actions->addWidget(lidar_network_apply_button_, 0, 1);
    auto* checks = new QHBoxLayout();
    checks->setSpacing(8);
    checks->addWidget(lidar_network_probe_button_, 1);
    checks->addWidget(lidar_network_discover_button_, 1);
    lidar_network_actions->addLayout(checks, 1, 0, 1, 2);
    lidar_network_root->addLayout(lidar_network_actions);
    lidar_network_status_label_ = new QLabel(
        uiText("Open a device to read end0 settings",
               "打开设备后读取 end0 设置"),
        lidar_network_group);
    lidar_network_status_label_->setWordWrap(true);
    lidar_network_status_label_->setStyleSheet(QStringLiteral(
        "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
        "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
    lidar_network_root->addWidget(lidar_network_status_label_);
    lidar_network_layout->addWidget(lidar_network_group);
    lidar_network_layout->addStretch(1);
    auto* power_group=new QGroupBox(uiText("LiDAR standby / wake","雷达待机 / 唤醒"),lidar_sidebar);
    auto* power_layout=new QVBoxLayout(power_group);
    lidar_power_panel_=new prism_viewer::ui::LidarPowerPanel(power_group);
    power_layout->addWidget(lidar_power_panel_);
    lidar_power_panel_->on_action=[this](prism::LidarModel model,int action){startLidarPowerOperation(model,action);};
    lidar_power_panel_->on_speed_action=[this](prism::LidarModel model,int action){startLidarPowerOperation(model,action,true);};
    lidar_power_layout->addWidget(power_group);
    lidar_power_layout->addStretch(1);
    lidar_point_cloud_widget_ =
        new prism_viewer::LidarPointCloudWidget(lidar_splitter);
    lidar_point_cloud_widget_->setObjectName(
        QStringLiteral("lidarPointCloudWidget"));
    lidar_point_cloud_widget_->setPointSize(
        lidar_point_size_spin_->value());
    connect(lidar_top_view_button, &QPushButton::clicked,
            lidar_point_cloud_widget_,
            &prism_viewer::LidarPointCloudWidget::setTopView);
    connect(lidar_reset_view_button, &QPushButton::clicked,
            lidar_point_cloud_widget_,
            &prism_viewer::LidarPointCloudWidget::resetView);
    lidar_splitter->addWidget(lidar_sidebar);
    lidar_splitter->addWidget(lidar_point_cloud_widget_);
    lidar_splitter->setStretchFactor(0, 0);
    lidar_splitter->setStretchFactor(1, 1);
    lidar_splitter->setSizes({360, 1100});

    wifi_hotspot_panel_ = new WifiHotspotPanel(tabs_);
    tabs_->addTab(wifi_hotspot_panel_, uiText("Network", "网络"));

    cors_panel_ = new CorsPanel(tabs_);
    gnss_visualization_ = new prism_viewer::ui::GnssVisualization(cors_panel_);
    gnss_visualization_->setObjectName(QStringLiteral("rtkVisualization"));
    cors_panel_->addVisualizationPage(gnss_visualization_);
    tabs_->addTab(cors_panel_, QStringLiteral("RTK"));

    dataset_page_ = new QWidget(tabs_);
    dataset_page_->setObjectName(QStringLiteral("datasetPage"));
    auto* dataset_layout = new QVBoxLayout(dataset_page_);
    dataset_layout->setContentsMargins(8, 8, 8, 8);
    dataset_layout->setSpacing(10);
    tabs_->addTab(dataset_page_,
                  uiText("Local Datasets", "本地数据集"));
    recording_drop_banner_=new QLabel(central);
    recording_drop_banner_->setObjectName(QStringLiteral("recordingDropWarning"));
    recording_drop_banner_->setWordWrap(true);
    recording_drop_banner_->setStyleSheet(prism_viewer::ui::recordingLossStyle());
    recording_drop_banner_->hide();root->addWidget(recording_drop_banner_);
    root->addWidget(tabs_, 1);

    auto* video_scroll = new QScrollArea(camera_splitter);
    video_scroll->setObjectName(QStringLiteral("liveCameraScrollArea"));
    video_scroll->setFrameShape(QFrame::NoFrame);
    video_scroll->setWidgetResizable(true);
    video_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* video_group = new QGroupBox(uiText("Live cameras", "实时相机"));
    auto* video_grid = new QGridLayout(video_group);
    video_grid->setContentsMargins(10, 14, 10, 10);
    video_grid->setHorizontalSpacing(10);
    video_grid->setVerticalSpacing(10);
    video_grid->setColumnStretch(0, 1);
    video_grid->setColumnStretch(1, 1);
    video_grid->setRowStretch(0, 1);
    video_grid->setRowStretch(1, 1);
    for (int i = 0; i < 4; ++i) {
      auto* tile = new QFrame(video_group);
      tile->setObjectName(QStringLiteral("cameraTile"));
      auto* tile_layout = new QVBoxLayout(tile);
      tile_layout->setContentsMargins(9, 8, 9, 9);
      tile_layout->setSpacing(7);

      auto* caption = new QLabel(uiText("Camera %1", "相机 %1").arg(i), tile);
      caption->setObjectName(QStringLiteral("cameraCaption"));
      image_labels_[i] = new ImageViewLabel(tile);
      image_labels_[i]->setObjectName(QStringLiteral("cameraImage"));
      image_labels_[i]->setMinimumSize(280, 160);
      image_labels_[i]->setCursor(Qt::PointingHandCursor);
      image_labels_[i]->clearImage(uiText("No frame", "无图像"));
      image_labels_[i]->setToolTip(
          uiText("Click to enlarge with four-camera thumbnails",
                 "点击可在新窗口放大查看，并使用四路缩略图切换"));
      image_labels_[i]->on_click = [this, i]() { showLiveCameraZoom(i); };
      if (i == 0) {
        image_labels_[i]->on_resize = [this](const QSize& size) {
          camera_preview_width_.store(
              std::clamp(size.width(), 1, kCameraPreviewWidth),
              std::memory_order_release);
          camera_preview_height_.store(
              std::clamp(size.height(), 1, kCameraPreviewHeight),
              std::memory_order_release);
        };
      }
      frame_labels_[i] = new CameraStatsLabel(
          uiText("RX frame=— fps=0.00 analog gain=—",
                 "接收帧=— 帧率=0.00 模拟增益=—"),
          tile);
      frame_labels_[i]->setObjectName(QStringLiteral("cameraStats"));
      // Contents determine height, never the width of the two camera columns.
      frame_labels_[i]->setMinimumWidth(0);
      frame_labels_[i]->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      frame_labels_[i]->setWordWrap(true);
      frame_labels_[i]->setTextFormat(Qt::PlainText);
      frame_labels_[i]->setToolTip(uiText(
          "Exposure and analog gain come from the same received frame's "
          "metadata, not the manual settings. A dash means unavailable. "
          "The low-latency preview may skip obsolete whole frame sets.",
          "曝光及模拟增益来自同一接收帧的实际元数据，不是手动设定值；"
          "— 表示未提供。低延迟预览可能跳过过时的整组帧。"));

      tile_layout->addWidget(caption);
      tile_layout->addWidget(image_labels_[i], 1);
      tile_layout->addWidget(frame_labels_[i]);
      video_grid->addWidget(tile, i / 2, i % 2);
    }
    // Small screens scroll the camera panel instead of overlapping images and
    // telemetry. Normal-size windows still show the complete 2x2 grid.
    video_scroll->setWidget(video_group);
    camera_splitter->addWidget(video_scroll);

    auto* camera_tools = new QTabWidget(camera_splitter);
    camera_tools->setObjectName(QStringLiteral("cameraTools"));
    camera_tools->setMinimumWidth(340);
    camera_stream_pages_ = new QStackedWidget(camera_tools);
    camera_stream_pages_->setObjectName(QStringLiteral("cameraStreamPages"));
    camera_encoding_panel_ = new CameraEncodingPanel(camera_stream_pages_);
    camera_stream_pages_->addWidget(camera_encoding_panel_);
    auto* raw_page = new QWidget(camera_stream_pages_);
    auto* raw_layout = new QVBoxLayout(raw_page);
    raw_layout->setContentsMargins(0, 0, 0, 0);
    auto* raw_group = new QGroupBox(uiText("Camera Stream", "相机流"), raw_page);
    auto* raw_group_layout = new QVBoxLayout(raw_group);
    raw_group_layout->setSpacing(10);
    raw_stream_description_ = new QLabel(raw_group);
    raw_stream_description_->setObjectName(QStringLiteral("rawStreamDescription"));
    raw_stream_description_->setWordWrap(true);
    raw_group_layout->addWidget(raw_stream_description_);
    auto* raw_hint = new QLabel(uiText(
        "Use the Exposure tab for runtime exposure and gain. JPEG quality does not apply to this stream.",
        "运行时曝光与增益在“曝光”页设置。此数据流不使用 JPEG 质量设置。"), raw_group);
    raw_hint->setWordWrap(true);
    raw_hint->setStyleSheet(QStringLiteral(
        "color: #475467; background: #f8fafc; border: 1px solid #e4e7ec;"
        "border-radius: 6px; padding: 7px 9px;"));
    raw_group_layout->addWidget(raw_hint);
    raw_record_status_label_ = new QLabel(uiText(
        "Record saves original RAW8 over USB3. Select a parent directory; a timestamped subdirectory is created automatically.",
        "通过 USB3 录制原始 RAW8。点击录制并选择父目录，将自动创建时间子目录。"), raw_group);
    raw_record_status_label_->setWordWrap(true);
    raw_group_layout->addWidget(raw_record_status_label_);
    raw_layout->addWidget(raw_group);
    raw_layout->addStretch(1);
    camera_stream_pages_->addWidget(raw_page);
    camera_tools->addTab(
        camera_stream_pages_, uiText("Stream", "相机流"));
    auto* exposure_scroll = new QScrollArea(camera_tools);
    exposure_scroll->setObjectName(
        QStringLiteral("cameraExposureScrollArea"));
    exposure_scroll->setFrameShape(QFrame::NoFrame);
    exposure_scroll->setWidgetResizable(true);
    exposure_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // Both exposure panels are validated at a 360-pixel content width. The
    // sidebar must additionally reserve the vertical scrollbar and tab frame;
    // a 340-pixel total width clips Chinese controls on Windows compact screens.
    camera_tools->setMinimumWidth(360 + exposure_scroll->verticalScrollBar()->sizeHint().width() + 8);
    auto* exposure_container = new QWidget(exposure_scroll);
    auto* exposure_layout = new QVBoxLayout(exposure_container);
    exposure_layout->setContentsMargins(0,0,0,0);
    camera_exposure_panel_ = new CameraExposurePanel(exposure_container);
    native_camera_control_panel_ = new prism_viewer::ui::NativeCameraControlPanel(exposure_container);
    native_camera_control_panel_->hide();
    exposure_layout->addWidget(camera_exposure_panel_);
    mixed_exposure_panel_=new prism_viewer::ui::MixedExposurePanel(exposure_container);
    exposure_layout->addWidget(mixed_exposure_panel_);
    mixed_exposure_panel_->hide();
    exposure_layout->addWidget(native_camera_control_panel_);
    exposure_scroll->setWidget(exposure_container);
    camera_tools->addTab(
        exposure_scroll, uiText("Exposure", "曝光"));

    auto* metadata_page = new QWidget(camera_tools);
    auto* metadata_layout = new QVBoxLayout(metadata_page);
    metadata_layout->setContentsMargins(8, 8, 8, 8);
    meta_text_ = new QPlainTextEdit(metadata_page);
    meta_text_->setReadOnly(true);
    meta_text_->setMaximumBlockCount(200);
    profile_meta_timer_ = new QTimer(meta_text_);
    profile_meta_timer_->setSingleShot(true);
    profile_meta_timer_->setInterval(static_cast<int>(kMetadataUiPeriod.count()));
    connect(profile_meta_timer_, &QTimer::timeout, this, [this] {
      QStringList rows;
      for (unsigned c=0; c<profile_meta_rows_.size(); ++c)
        if (!profile_meta_rows_[c].isEmpty())
          rows << uiText("Camera %1\n%2","相机 %1\n%2").arg(c).arg(profile_meta_rows_[c]);
      meta_text_->setPlainText(rows.join(QStringLiteral("\n\n")));
    });
    metadata_layout->addWidget(meta_text_);
    camera_tools->addTab(metadata_page, uiText("Metadata", "元数据"));
    camera_tools_ = camera_tools;
    camera_splitter->addWidget(camera_tools);
    camera_splitter->setStretchFactor(0, 4);
    camera_splitter->setStretchFactor(1, 1);
    camera_splitter->setSizes({1040, 360});

    live_camera_zoom_dialog_ = new CameraZoomDialog(this);
    live_camera_zoom_dialog_->on_selected_camera_changed =
        [this](int camera) {
          live_camera_zoom_camera_.store(camera, std::memory_order_release);
        };
    live_camera_zoom_dialog_->on_visibility_changed =
        [this](bool visible) {
          live_camera_zoom_visible_.store(visible, std::memory_order_release);
          updateVisualizationActivity();
        };

    auto* dataset_controls = new QHBoxLayout();
    dataset_open_button_ = new QPushButton(
        uiText("Open Dataset...", "打开数据集..."), dataset_page_);
    dataset_validate_button_ = new QPushButton(
        uiText("Validate Dataset...", "验证数据集..."), dataset_page_);
    dataset_validate_button_->setObjectName(
        QStringLiteral("datasetValidateButton"));
    dataset_validate_button_->setToolTip(uiText(
        "Check manifests, required streams, timestamps, container ranges, "
        "JPEG payloads, and LiDAR record sizes",
        "检查清单、必需数据流、时间戳、容器边界、JPEG 数据和雷达记录长度"));
    dataset_export_rosbag_button_ = new QPushButton(
        uiText("Export ROS Bag...", "导出 ROS Bag..."), dataset_page_);
    dataset_export_rosbag_button_->setEnabled(false);
    dataset_export_images_button_ = new QPushButton(uiText("Export Data...", "导出数据……"), dataset_page_);
    dataset_export_images_button_->setObjectName(QStringLiteral("datasetExportImagesButton"));
    dataset_export_images_button_->setEnabled(false);
    dataset_export_images_button_->setToolTip(uiText("Images, IMU, LiDAR and RTK/GNSS in common formats", "将相机、IMU、雷达和 RTK/GNSS 导出为通用格式"));
    auto* data_export_menu = new QMenu(dataset_export_images_button_);
    dataset_export_common_action_ = data_export_menu->addAction(uiText("Common Directory (Images / CSV / PCD)...", "通用目录（图片／CSV／PCD）……"));
    dataset_export_common_action_->setObjectName(QStringLiteral("datasetExportCommonAction"));
    dataset_export_images_action_ = data_export_menu->addAction(uiText("Images Only (JPEG / RAW8 PNG)...", "仅图片序列（原始 JPEG／RAW8 PNG）……"));
    dataset_export_png_action_ = data_export_menu->addAction(uiText("PNG Image Sequence...", "PNG 图片序列……"));
    dataset_export_png_action_->setObjectName(QStringLiteral("datasetExportPngAction"));
    dataset_export_images_button_->setMenu(data_export_menu);
    connect(dataset_export_common_action_, &QAction::triggered, this, [this] { exportLoadedDatasetCommon(); });
    connect(dataset_export_images_action_, &QAction::triggered, this, [this] { exportLoadedDatasetImages(ImageSequenceFormat::Original); });
    connect(dataset_export_png_action_, &QAction::triggered, this, [this] { exportLoadedDatasetImages(ImageSequenceFormat::Png); });
    dataset_metadata_toggle_button_ = new QPushButton(
        uiText("Show Metadata", "显示 Metadata"), dataset_page_);
    dataset_metadata_toggle_button_->setObjectName(
        QStringLiteral("datasetMetadataToggleButton"));
    dataset_metadata_toggle_button_->setCheckable(true);
    auto* rosbag_export_menu = new QMenu(dataset_export_rosbag_button_);
    auto* export_ros1_action = rosbag_export_menu->addAction(
        uiText("ROS1 Bag (.bag)", "ROS1 Bag（.bag）"));
    auto* export_ros2_action = rosbag_export_menu->addAction(
        uiText("ROS2 Bag (SQLite3)", "ROS2 Bag（SQLite3）"));
    dataset_export_rosbag_button_->setMenu(rosbag_export_menu);
    connect(export_ros1_action, &QAction::triggered, this,
            [this]() { exportLoadedDatasetRosbag(RosbagFormat::Ros1); });
    connect(export_ros2_action, &QAction::triggered, this,
            [this]() { exportLoadedDatasetRosbag(RosbagFormat::Ros2); });
    dataset_path_label_ = new QLabel(
        uiText("No dataset loaded", "尚未加载数据集"), dataset_page_);
    dataset_path_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    dataset_path_label_->setStyleSheet(QStringLiteral(
        "background: #ffffff; border: 1px solid #d9e2ef; border-radius: 6px;"
        "padding: 7px 10px; color: #344054;"));
    dataset_controls->addWidget(dataset_open_button_);
    auto* rk_download = new QPushButton(uiText("Download from RK...", "从 RK 导出……"), dataset_page_);
    rk_download->setObjectName(QStringLiteral("datasetDownloadRkButton"));
    connect(rk_download, &QPushButton::clicked, this, [this] {
      if (!client_.isOpen()) { showOpenDeviceHint(uiText("RK datasets", "RK 数据集")); return; }
      if (worker_running_ || rosbag_export_running_ || dataset_recorder_.isActive() ||
          time_sync_running_ || wifi_operation_running_ || camera_exposure_operation_running_ ||
          camera_encoding_operation_running_ || lidar_network_operation_running_ ||
          upgrade_running_ || cors_session_.active() || client_.streamTransferActive()) {
        QMessageBox::information(this, uiText("RK dataset export", "RK 数据集导出"),
          uiText("Stop capture/recording and host CORS, and wait for device operations to finish before downloading.", "请先停止采集/录制和主机 CORS，并等待设备操作完成，再下载数据。"));
        return;
      }
      prism_viewer::dataset::RkDatasetAccess access;
      access.list = [this] { return withClientIo([this] { return client_.recordedDatasets(); }); };
      access.download = [this](const std::string& name, const std::string& parent,
          const prism::DatasetProgress& progress, const prism::DatasetCancel& cancel) {
        return withClientIo([&] { return client_.downloadRecordedDataset(name,parent,progress,cancel); });
      };
      prism_viewer::ui::showRkDatasetDialog(this, std::move(access), [this](const QString& path) { loadRecordedDataset(path, true); });
    });
    dataset_controls->addWidget(rk_download);
    dataset_controls->addWidget(dataset_validate_button_);
    dataset_controls->addWidget(dataset_export_rosbag_button_);
    dataset_controls->addWidget(dataset_export_images_button_);
    dataset_controls->addWidget(dataset_metadata_toggle_button_);
    dataset_controls->addWidget(dataset_path_label_, 1);
    dataset_layout->addLayout(dataset_controls);

    dataset_summary_label_ = new QLabel(dataset_page_);
    dataset_summary_label_->setWordWrap(true);
    dataset_summary_label_->setStyleSheet(QStringLiteral(
        "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
        "border-radius: 6px; padding: 8px 10px;"));
    dataset_layout->addWidget(dataset_summary_label_);
    dataset_summary_label_->hide();

    auto* dataset_navigation = new QHBoxLayout();
    dataset_previous_frame_button_ = new QPushButton(
        uiText("Previous", "上一帧"), dataset_page_);
    dataset_previous_frame_button_->setObjectName(
        QStringLiteral("datasetPreviousFrameButton"));
    dataset_previous_frame_button_->setEnabled(false);
    dataset_playback_button_ = new QPushButton(
        uiText("Play", "播放"), dataset_page_);
    dataset_playback_button_->setObjectName(
        QStringLiteral("datasetPlaybackButton"));
    dataset_playback_button_->setEnabled(false);
    dataset_next_frame_button_ = new QPushButton(
        uiText("Next", "下一帧"), dataset_page_);
    dataset_next_frame_button_->setObjectName(
        QStringLiteral("datasetNextFrameButton"));
    dataset_next_frame_button_->setEnabled(false);
    dataset_playback_position_label_ = new QLabel(
        uiText("Timeline: -", "时间线：-"), dataset_page_);
    dataset_playback_position_label_->setObjectName(
        QStringLiteral("datasetPlaybackPositionLabel"));
    dataset_frame_label_ = new QLabel(
        uiText("Frame: -", "帧：-"), dataset_page_);
    dataset_frame_label_->setObjectName(
        QStringLiteral("datasetFrameLabel"));
    dataset_frame_label_->setWordWrap(true);
    dataset_frame_label_->setTextInteractionFlags(
        Qt::TextSelectableByMouse);
    dataset_frame_label_->setSizePolicy(
        QSizePolicy::Ignored, QSizePolicy::Preferred);
    dataset_frame_label_->setMinimumWidth(0);
    auto* dataset_frame_jump_label = new QLabel(
        uiText("Go to frame", "跳到帧"), dataset_page_);
    dataset_frame_jump_spin_ = new QSpinBox(dataset_page_);
    dataset_frame_jump_spin_->setObjectName(
        QStringLiteral("datasetFrameJumpSpin"));
    dataset_frame_jump_spin_->setRange(1, 1);
    dataset_frame_jump_spin_->setKeyboardTracking(false);
    dataset_frame_jump_spin_->setEnabled(false);
    dataset_frame_jump_spin_->setToolTip(uiText(
        "Enter a 1-based camera frame number",
        "输入从 1 开始的相机帧号"));
    dataset_frame_jump_button_ = new QPushButton(
        uiText("Go", "跳转"), dataset_page_);
    dataset_frame_jump_button_->setObjectName(
        QStringLiteral("datasetFrameJumpButton"));
    dataset_frame_jump_button_->setEnabled(false);
    dataset_frame_slider_ = new QSlider(Qt::Horizontal, dataset_page_);
    dataset_frame_slider_->setObjectName(QStringLiteral("datasetFrameSlider"));
    dataset_frame_slider_->setEnabled(false);
    dataset_frame_slider_->setRange(0, 0);
    dataset_navigation->addWidget(dataset_previous_frame_button_);
    dataset_navigation->addWidget(dataset_playback_button_);
    dataset_navigation->addWidget(dataset_next_frame_button_);
    dataset_navigation->addSpacing(8);
    dataset_navigation->addWidget(dataset_playback_position_label_);
    dataset_navigation->addSpacing(8);
    dataset_navigation->addWidget(dataset_frame_jump_label);
    dataset_navigation->addWidget(dataset_frame_jump_spin_);
    dataset_navigation->addWidget(dataset_frame_jump_button_);
    dataset_layout->addLayout(dataset_navigation);
    dataset_layout->addWidget(dataset_frame_label_);
    // Keep the progress control on its own row. The frame label includes the
    // per-camera exposure values, whose digit count changes between frames;
    // sharing a row made Qt resize the slider whenever that text changed.
    dataset_layout->addWidget(dataset_frame_slider_);
    dataset_playback_timer_ = new QTimer(this);
    dataset_playback_timer_->setSingleShot(true);
    dataset_playback_timer_->setTimerType(Qt::PreciseTimer);

    dataset_sensor_tabs_ = new QTabWidget(dataset_page_);
    dataset_sensor_tabs_->setObjectName(QStringLiteral("datasetSensorTabs"));

    auto* dataset_images_group = new QGroupBox(
        uiText("Recorded camera frame set", "已记录的四路相机帧集"),
        dataset_sensor_tabs_);
    dataset_images_group->setObjectName(QStringLiteral("datasetCameraTab"));
    auto* dataset_images_grid = new QGridLayout(dataset_images_group);
    dataset_images_grid->setHorizontalSpacing(10);
    dataset_images_grid->setVerticalSpacing(10);
    dataset_images_grid->setColumnStretch(0, 1);
    dataset_images_grid->setColumnStretch(1, 1);
    dataset_images_grid->setRowStretch(0, 1);
    dataset_images_grid->setRowStretch(1, 1);
    for (int camera = 0; camera < 4; ++camera) {
      auto* tile = new QFrame(dataset_images_group);
      tile->setObjectName(QStringLiteral("cameraTile"));
      auto* stack = new QVBoxLayout(tile);
      stack->setContentsMargins(9, 8, 9, 9);
      stack->setSpacing(7);
      auto* dataset_caption = new QLabel(
          uiText("Camera %1", "相机 %1").arg(camera), tile);
      dataset_caption->setObjectName(QStringLiteral("cameraCaption"));
      stack->addWidget(dataset_caption);
      dataset_image_labels_[camera] = new ImageViewLabel(tile);
      dataset_image_labels_[camera]->setObjectName(QStringLiteral("cameraImage"));
      dataset_image_labels_[camera]->setMinimumSize(160, 100);
      dataset_image_labels_[camera]->setCursor(Qt::PointingHandCursor);
      dataset_image_labels_[camera]->clearImage(
          uiText("No dataset frame", "无数据集图像"));
      dataset_image_labels_[camera]->on_click =
          [this, camera]() { showDatasetCameraZoom(camera); };
      stack->addWidget(dataset_image_labels_[camera], 1);
      dataset_images_grid->addWidget(tile, camera / 2, camera % 2);
    }
    auto* dataset_imu_group = new QGroupBox(
        uiText("Onboard IMU playback", "板载 IMU 回放"),
        dataset_sensor_tabs_);
    dataset_imu_group->setObjectName(QStringLiteral("datasetImuTab"));
    auto* dataset_imu_layout = new QVBoxLayout(dataset_imu_group);
    dataset_imu_layout->setContentsMargins(8, 12, 8, 8);
    dataset_imu_layout->setSpacing(6);
    auto* dataset_imu_header = new QHBoxLayout();
    dataset_imu_header->setSpacing(6);
    dataset_imu_header->addWidget(
        new QLabel(uiText("Show:", "显示："), dataset_imu_group));
    dataset_imu_selector_group_ = new QButtonGroup(dataset_imu_group);
    dataset_imu_selector_group_->setExclusive(true);
    dataset_imu0_selector_ = new QPushButton(
        QStringLiteral("IMU 0"), dataset_imu_group);
    dataset_imu1_selector_ = new QPushButton(
        QStringLiteral("IMU 1"), dataset_imu_group);
    dataset_imu0_selector_->setObjectName(
        QStringLiteral("datasetImuSelectButton"));
    dataset_imu1_selector_->setObjectName(
        QStringLiteral("datasetImuSelectButton"));
    dataset_imu0_selector_->setCheckable(true);
    dataset_imu1_selector_->setCheckable(true);
    dataset_imu_selector_group_->addButton(dataset_imu0_selector_, 0);
    dataset_imu_selector_group_->addButton(dataset_imu1_selector_, 1);
    dataset_imu0_selector_->setChecked(true);
    dataset_imu_header->addWidget(dataset_imu0_selector_);
    dataset_imu_header->addWidget(dataset_imu1_selector_);
    dataset_imu_status_label_ = new QLabel(
        uiText("No dataset IMU loaded", "尚未加载数据集 IMU"),
        dataset_imu_group);
    dataset_imu_status_label_->setObjectName(
        QStringLiteral("datasetImuPlaybackStatusLabel"));
    dataset_imu_status_label_->setStyleSheet(QStringLiteral(
        "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
        "border-radius: 5px; padding: 4px 8px;"));
    dataset_imu_header->addWidget(dataset_imu_status_label_, 1);
    dataset_imu_layout->addLayout(dataset_imu_header);
    dataset_imu_plot_ = new ImuPlotWidget(
        dataset_imu_group, QStringLiteral("datasetImu"));
    dataset_imu_plot_->setObjectName(
        QStringLiteral("datasetImuPlotWidget"));
    dataset_imu_plot_->setMinimumHeight(220);
    dataset_imu_layout->addWidget(dataset_imu_plot_, 1);

    auto* dataset_lidar_group = new QGroupBox(
        uiText("LiDAR playback", "雷达回放"), dataset_sensor_tabs_);
    dataset_lidar_group->setObjectName(QStringLiteral("datasetLidarTab"));
    auto* dataset_lidar_layout = new QVBoxLayout(dataset_lidar_group);
    dataset_lidar_layout->setContentsMargins(8, 12, 8, 8);
    dataset_lidar_layout->setSpacing(6);
    auto* dataset_lidar_header = new QHBoxLayout();
    dataset_lidar_header->setSpacing(6);
    dataset_lidar_status_label_ = new QLabel(
        uiText("No dataset LiDAR loaded", "尚未加载数据集雷达"),
        dataset_lidar_group);
    dataset_lidar_status_label_->setObjectName(
        QStringLiteral("datasetLidarPlaybackStatusLabel"));
    dataset_lidar_status_label_->setStyleSheet(QStringLiteral(
        "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
        "border-radius: 5px; padding: 4px 8px;"));
    auto* dataset_lidar_top_view_button = new QPushButton(
        uiText("Top view", "俯视"), dataset_lidar_group);
    auto* dataset_lidar_reset_view_button = new QPushButton(
        uiText("Reset view", "重置视角"), dataset_lidar_group);
    dataset_lidar_header->addWidget(dataset_lidar_status_label_, 1);
    dataset_lidar_header->addWidget(dataset_lidar_top_view_button);
    dataset_lidar_header->addWidget(dataset_lidar_reset_view_button);
    auto* dataset_lidar_rotation_button = new QPushButton(dataset_lidar_group);
    dataset_lidar_rotation_button->setObjectName(QStringLiteral("datasetLidarRotationButton"));
    dataset_lidar_header->addWidget(dataset_lidar_rotation_button);
    dataset_lidar_layout->addLayout(dataset_lidar_header);
    dataset_lidar_imu_status_label_ = new QLabel(
        uiText("Dataset LiDAR IMU: no playback sample",
               "数据集雷达 IMU：尚无回放样本"),
        dataset_lidar_group);
    dataset_lidar_imu_status_label_->setObjectName(
        QStringLiteral("datasetLidarImuPlaybackStatusLabel"));
    dataset_lidar_imu_status_label_->setStyleSheet(QStringLiteral(
        "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
        "border-radius: 5px; padding: 4px 8px;"));
    dataset_lidar_layout->addWidget(dataset_lidar_imu_status_label_);
    dataset_lidar_point_cloud_widget_ =
        new prism_viewer::LidarPointCloudWidget(dataset_lidar_group);
    dataset_lidar_point_cloud_widget_->setObjectName(
        QStringLiteral("datasetLidarPointCloudWidget"));
    dataset_lidar_point_cloud_widget_->setMinimumSize(0, 220);
    dataset_lidar_point_cloud_widget_->setPointSize(
        lidar_point_size_spin_->value());
    auto* lidar_rotation_settings = new QSettings(
        QStringLiteral("DIBULI"), QStringLiteral("PrismViewer"), this);
    new prism_viewer::ui::LidarRotationControls(*lidar_rotation_settings,
        *lidar_point_cloud_widget_, *dataset_lidar_point_cloud_widget_,
        *lidar_rotation_button, *dataset_lidar_rotation_button, this);
    dataset_lidar_layout->addWidget(dataset_lidar_point_cloud_widget_, 1);
    connect(dataset_lidar_top_view_button, &QPushButton::clicked,
            dataset_lidar_point_cloud_widget_,
            &prism_viewer::LidarPointCloudWidget::setTopView);
    connect(dataset_lidar_reset_view_button, &QPushButton::clicked,
            dataset_lidar_point_cloud_widget_,
            &prism_viewer::LidarPointCloudWidget::resetView);
    connect(dataset_imu_selector_group_,
            QOverload<QAbstractButton*, bool>::of(
                &QButtonGroup::buttonToggled),
            this, [this](QAbstractButton* button, bool checked) {
              if (checked && dataset_imu_plot_ != nullptr) {
                dataset_imu_plot_->setSensor(
                    dataset_imu_selector_group_->id(button));
              }
            });

    auto add_sensor_tab = [this](QWidget* content, const QString& title) {
      // Keep each view's real minimum size inside a scrollable viewport.
      // Small desktops must not squeeze camera tiles or cut chart axes off.
      content->layout()->setSizeConstraint(QLayout::SetMinimumSize);
      auto* scroll = new QScrollArea(dataset_sensor_tabs_);
      scroll->setObjectName(content->objectName() + QStringLiteral("Scroll"));
      scroll->setFrameShape(QFrame::NoFrame);
      scroll->setWidgetResizable(true);
      scroll->setWidget(content);
      dataset_sensor_tabs_->addTab(scroll, title);
    };
    add_sensor_tab(dataset_images_group, uiText("Camera", "相机"));
    add_sensor_tab(dataset_imu_group, QStringLiteral("IMU"));
    add_sensor_tab(dataset_lidar_group, QStringLiteral("LiDAR"));
    auto* dataset_gnss_group = new QGroupBox(QStringLiteral("RTK / GNSS"),dataset_sensor_tabs_);
    dataset_gnss_group->setObjectName(QStringLiteral("datasetGnssTab"));
    auto* dataset_gnss_layout = new QVBoxLayout(dataset_gnss_group);
    dataset_gnss_status_ = new QLabel(dataset_gnss_group);
    dataset_gnss_status_->setObjectName(QStringLiteral("datasetGnssPlaybackStatus"));
    dataset_gnss_status_->setWordWrap(true);dataset_gnss_layout->addWidget(dataset_gnss_status_);
    dataset_gnss_seek_ = new QSlider(Qt::Horizontal,dataset_gnss_group);
    dataset_gnss_seek_->setObjectName(QStringLiteral("datasetGnssSeek"));
    dataset_gnss_seek_->setAccessibleName(uiText("RTK / GNSS playback position","RTK / GNSS 回放位置"));
    dataset_gnss_layout->addWidget(dataset_gnss_seek_);
    dataset_gnss_view_ = new prism_viewer::ui::GnssVisualization(dataset_gnss_group);
    dataset_gnss_view_->setPlaybackMode();dataset_gnss_layout->addWidget(dataset_gnss_view_,1);
    add_sensor_tab(dataset_gnss_group,QStringLiteral("RTK / GNSS"));
    connect(dataset_gnss_seek_,&QSlider::valueChanged,this,[this](int index){
      const auto& rows=dataset_playback_data_.gnss_observations;
      if(index<0||size_t(index)>=rows.size())return;
      seekDatasetPlaybackToTimestamp(rows[size_t(index)].timestamp_us);
      if(!dataset_gnss_independent_view_) {
        const auto& events=activeDatasetTimeline();
        for(size_t i=dataset_playback_cursor_;i>0;--i)if(events[i-1].type==DatasetPlaybackEventType::CameraFrame){
          dispatchDatasetPlaybackEvent(events[i-1]);break;
        }
      }
      if(dataset_playback_active_)restartDatasetPlaybackClock();
      updateDatasetPlaybackControls();
    });
    dataset_layout->addWidget(dataset_sensor_tabs_, 1);
    connect(dataset_sensor_tabs_, &QTabWidget::currentChanged, this,
            [this](int index) {
              selectDatasetClock(index);
              updateVisualizationActivity();
            });

    dataset_details_ = new QPlainTextEdit(dataset_page_);
    dataset_details_->setObjectName(QStringLiteral("datasetMetadataDetails"));
    dataset_details_->setReadOnly(true);
    dataset_details_->setMaximumHeight(120);
    dataset_details_->setVisible(false);
    dataset_layout->addWidget(dataset_details_);
    dataset_camera_zoom_dialog_ = new CameraZoomDialog(this);

    QSettings imu_unit_settings(QStringLiteral("DIBULI"),
                                QStringLiteral("PrismViewer"));
    const auto stored_acceleration_unit =
        prism_viewer::imu_units::parseAccelerationUnit(
            imu_unit_settings
                .value(QStringLiteral("imu/acceleration_unit"),
                       unitTokenText(
                           prism_viewer::imu_units::kDefaultAccelerationUnit))
                .toString()
                .toStdString());
    acceleration_unit_ = stored_acceleration_unit.value_or(
        prism_viewer::imu_units::kDefaultAccelerationUnit);
    const auto stored_angular_velocity_unit =
        prism_viewer::imu_units::parseAngularVelocityUnit(
            imu_unit_settings
                .value(
                    QStringLiteral("imu/angular_velocity_unit"),
                    unitTokenText(prism_viewer::imu_units::
                                      kDefaultAngularVelocityUnit))
                .toString()
                .toStdString());
    angular_velocity_unit_ = stored_angular_velocity_unit.value_or(
        prism_viewer::imu_units::kDefaultAngularVelocityUnit);
    const auto stored_temperature_unit =
        prism_viewer::imu_units::parseTemperatureUnit(
            imu_unit_settings
                .value(QStringLiteral("imu/temperature_unit"),
                       unitTokenText(
                           prism_viewer::imu_units::kDefaultTemperatureUnit))
                .toString()
                .toStdString());
    temperature_unit_ = stored_temperature_unit.value_or(
        prism_viewer::imu_units::kDefaultTemperatureUnit);

    imu_table_ = new QTableWidget(2, 13, imu_page_);
    updateImuTableUnitHeaders();
    imu_table_->verticalHeader()->setVisible(false);
    imu_table_->verticalHeader()->setDefaultSectionSize(24);
    imu_table_->horizontalHeader()->setMinimumSectionSize(48);
    imu_table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    imu_table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    imu_table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    imu_table_->horizontalHeader()->setStretchLastSection(true);
    imu_table_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    imu_table_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    imu_table_->setAlternatingRowColors(true);
    imu_table_->setMinimumWidth(0);
    imu_table_->setMinimumHeight(96);
    imu_table_->setMaximumHeight(120);
    for (int row = 0; row < 2; ++row) {
      imu_table_->setItem(row, 0, new QTableWidgetItem(QString::number(row)));
      for (int col = 1; col < imu_table_->columnCount(); ++col) {
        imu_table_->setItem(row, col, new QTableWidgetItem(QStringLiteral("-")));
      }
    }
    auto* imu_group = new QGroupBox(QStringLiteral("IMU"), imu_page_);
    auto* imu_layout = new QVBoxLayout(imu_group);
    auto* imu_plot_controls = new QHBoxLayout();
    imu_plot_controls->addWidget(new QLabel(uiText("Live plot:", "实时曲线："), imu_group));
    imu_selector_group_ = new QButtonGroup(imu_group);
    imu_selector_group_->setExclusive(true);
    imu0_selector_ = new QPushButton(QStringLiteral("IMU 0"), imu_group);
    imu1_selector_ = new QPushButton(QStringLiteral("IMU 1"), imu_group);
    imu0_selector_->setObjectName(QStringLiteral("imuSelectButton"));
    imu1_selector_->setObjectName(QStringLiteral("imuSelectButton"));
    imu0_selector_->setCheckable(true);
    imu1_selector_->setCheckable(true);
    imu_selector_group_->addButton(imu0_selector_, 0);
    imu_selector_group_->addButton(imu1_selector_, 1);
    imu0_selector_->setChecked(true);
    imu_plot_controls->addWidget(imu0_selector_);
    imu_plot_controls->addWidget(imu1_selector_);
    imu_plot_controls->addStretch(1);
    imu_record_status_label_ = new QLabel(
        uiText("Not recording", "未录制"), imu_group);
    imu_record_status_label_->setStyleSheet(QStringLiteral(
        "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
        "border-radius: 5px; padding: 4px 8px; font-weight: 600;"));
    imu_plot_controls->addWidget(imu_record_status_label_);
    imu_alarm_label_ = new QLabel(
        uiText("Timestamp interval: OK", "时间戳间隔：正常"), imu_group);
    imu_alarm_label_->setStyleSheet(QStringLiteral(
        "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
        "border-radius: 5px; padding: 4px 8px; font-weight: 600;"));
    imu_plot_controls->addWidget(imu_alarm_label_);
    imu_layout->addLayout(imu_plot_controls);

    auto* imu_unit_controls = new QHBoxLayout();
    imu_unit_controls->setSpacing(8);
    imu_unit_controls->addWidget(
        new QLabel(uiText("Acceleration:", "加速度："), imu_group));
    imu_acceleration_unit_selector_ = new QComboBox(imu_group);
    imu_acceleration_unit_selector_->setObjectName(
        QStringLiteral("imuAccelerationUnitCombo"));
    imu_acceleration_unit_selector_->addItem(
        accelerationUnitText(AccelerationUnit::Gravity),
        static_cast<int>(AccelerationUnit::Gravity));
    imu_acceleration_unit_selector_->addItem(
        accelerationUnitText(AccelerationUnit::MetresPerSecondSquared),
        static_cast<int>(AccelerationUnit::MetresPerSecondSquared));
    imu_acceleration_unit_selector_->addItem(
        accelerationUnitText(AccelerationUnit::MilliGravity),
        static_cast<int>(AccelerationUnit::MilliGravity));
    imu_acceleration_unit_selector_->setCurrentIndex(
        imu_acceleration_unit_selector_->findData(
            static_cast<int>(acceleration_unit_)));
    imu_acceleration_unit_selector_->setToolTip(uiText(
        "Choose g, SI acceleration, or milli-g for the live table and plot. "
        "Recorded datasets remain in m/s².",
        "选择实时表格和曲线使用 g、SI 加速度或 mg；录制的数据集仍使用 "
        "m/s²。"));
    imu_unit_controls->addWidget(imu_acceleration_unit_selector_);

    imu_unit_controls->addWidget(
        new QLabel(uiText("Angular rate:", "角速度："), imu_group));
    imu_angular_velocity_unit_selector_ = new QComboBox(imu_group);
    imu_angular_velocity_unit_selector_->setObjectName(
        QStringLiteral("imuAngularVelocityUnitCombo"));
    imu_angular_velocity_unit_selector_->addItem(
        angularVelocityUnitText(AngularVelocityUnit::DegreesPerSecond),
        static_cast<int>(AngularVelocityUnit::DegreesPerSecond));
    imu_angular_velocity_unit_selector_->addItem(
        angularVelocityUnitText(AngularVelocityUnit::RadiansPerSecond),
        static_cast<int>(AngularVelocityUnit::RadiansPerSecond));
    imu_angular_velocity_unit_selector_->addItem(
        angularVelocityUnitText(
            AngularVelocityUnit::MilliDegreesPerSecond),
        static_cast<int>(AngularVelocityUnit::MilliDegreesPerSecond));
    imu_angular_velocity_unit_selector_->setCurrentIndex(
        imu_angular_velocity_unit_selector_->findData(
            static_cast<int>(angular_velocity_unit_)));
    imu_angular_velocity_unit_selector_->setToolTip(uiText(
        "Choose degrees/s, radians/s, or mdps for the live table and plot. "
        "Recorded datasets remain in rad/s.",
        "选择实时表格和曲线使用度/秒、弧度/秒或 mdps；录制的数据集仍使用 "
        "rad/s。"));
    imu_unit_controls->addWidget(imu_angular_velocity_unit_selector_);

    imu_unit_controls->addWidget(
        new QLabel(uiText("Temperature:", "温度："), imu_group));
    imu_temperature_unit_selector_ = new QComboBox(imu_group);
    imu_temperature_unit_selector_->setObjectName(
        QStringLiteral("imuTemperatureUnitCombo"));
    imu_temperature_unit_selector_->addItem(
        temperatureUnitText(TemperatureUnit::Celsius),
        static_cast<int>(TemperatureUnit::Celsius));
    imu_temperature_unit_selector_->addItem(
        temperatureUnitText(TemperatureUnit::MilliCelsius),
        static_cast<int>(TemperatureUnit::MilliCelsius));
    imu_temperature_unit_selector_->setCurrentIndex(
        imu_temperature_unit_selector_->findData(
            static_cast<int>(temperature_unit_)));
    imu_temperature_unit_selector_->setToolTip(uiText(
        "Choose degrees Celsius or milli-degrees Celsius for the live table.",
        "选择实时表格使用摄氏度或毫摄氏度。"));
    imu_unit_controls->addWidget(imu_temperature_unit_selector_);
    imu_unit_controls->addStretch(1);
    imu_layout->addLayout(imu_unit_controls);

    imu_layout->addWidget(imu_table_);
    imu_plot_ = new ImuPlotWidget(imu_group);
    imu_plot_->setUnits(acceleration_unit_, angular_velocity_unit_);
    dataset_imu_plot_->setUnits(acceleration_unit_,
                                angular_velocity_unit_);
    imu_layout->addWidget(imu_plot_, 1);
    imu_page_layout->addWidget(imu_group, 4);

    log_dialog_ = new QDialog(this);
    log_dialog_->setWindowTitle(uiText("Prism Viewer Log", "Prism Viewer 日志"));
    log_dialog_->setMinimumSize(720, 420);
    log_dialog_->resize(1100, 720);
    auto* log_dialog_layout = new QVBoxLayout(log_dialog_);
    log_dialog_layout->setContentsMargins(12, 12, 12, 12);
    log_dialog_layout->setSpacing(8);
    log_text_ = new QPlainTextEdit(log_dialog_);
    log_text_->setReadOnly(true);
    log_text_->setLineWrapMode(QPlainTextEdit::NoWrap);
    log_text_->setMaximumBlockCount(5000);
    log_text_->setStyleSheet(QStringLiteral(
        "QPlainTextEdit { background: #101828; color: #e4e7ec; border: 1px solid #344054;"
        "font-family: Consolas, 'Courier New', monospace; font-size: 10pt; }"));
    log_dialog_layout->addWidget(log_text_, 1);
    auto* log_actions = new QHBoxLayout();
    log_auto_scroll_ = new QCheckBox(uiText("Auto-scroll", "自动滚动"), log_dialog_);
    log_auto_scroll_->setChecked(true);
    auto* copy_log_button = new QPushButton(uiText("Copy All", "全部复制"), log_dialog_);
    auto* clear_log_button = new QPushButton(uiText("Clear", "清空"), log_dialog_);
    auto* close_log_button = new QPushButton(uiText("Close", "关闭"), log_dialog_);
    auto* device_logs_button = new QPushButton(uiText("Export device logs ZIP…", "导出设备日志 ZIP……"), log_dialog_);
    device_logs_button->setObjectName(QStringLiteral("exportDeviceLogsButton"));
    log_actions->addWidget(device_logs_button);
    connect(device_logs_button,&QPushButton::clicked,this,[this] {
      if(!client_.isOpen()){showOpenDeviceHint(uiText("Device logs","设备日志"));return;}
      if(worker_running_||rosbag_export_running_||dataset_recorder_.isActive()||rawRecordingActive()||
          time_sync_running_||wifi_operation_running_||camera_exposure_operation_running_||
          camera_encoding_operation_running_||lidar_network_operation_running_||upgrade_running_||
          device_logs_running_||cors_session_.active()||client_.streamTransferActive()) {
        QMessageBox::information(log_dialog_,uiText("Device logs","设备日志"),
          uiText("Stop capture/recording and host CORS, and wait for device operations to finish before exporting logs.",
                 "请先停止采集、录制和主机 CORS，并等待设备操作完成，再导出日志。"));return;
      }
      auto path=QFileDialog::getSaveFileName(log_dialog_,uiText("Save device logs","保存设备日志"),
        QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)).filePath(
          QStringLiteral("prism-device-logs-%1.zip").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")))),
        QStringLiteral("ZIP (*.zip)"));
      if(path.isEmpty())return;
      if(!path.endsWith(QStringLiteral(".zip"),Qt::CaseInsensitive))path+=QStringLiteral(".zip");
      device_logs_running_=true;refreshControls();
      prism_viewer::ui::showDeviceLogsDialog(log_dialog_,path,[this](const prism::DeviceLogProgress& p,const prism::DeviceLogCancel& c){
        return withClientIo([&]{return client_.deviceLogArchive(p,c);});
      });
      device_logs_running_=false;refreshControls();
    });
    log_actions->addWidget(log_auto_scroll_);
    log_actions->addStretch(1);
    log_actions->addWidget(copy_log_button);
    log_actions->addWidget(clear_log_button);
    log_actions->addWidget(close_log_button);
    log_dialog_layout->addLayout(log_actions);

    setCentralWidget(central);

    connect(open_device_button_, &QPushButton::clicked,
            this, [this]() { openDevice(); });
    connect(refresh_devices_button_, &QPushButton::clicked,
            this, [this]() { refreshDeviceList(); });
    connect(language_selector_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int index) {
              const QString language = language_selector_->itemData(index).toString();
              const bool requested_chinese = language == QStringLiteral("zh_CN");
              if (requested_chinese ==
                  prism_viewer::common::chineseUi()) {
                return;
              }
              QSettings(QStringLiteral("DIBULI"), QStringLiteral("PrismViewer"))
                  .setValue(QStringLiteral("language"), language);
              QStringList arguments = QCoreApplication::arguments();
              if (!arguments.isEmpty()) arguments.removeFirst();
              QProcess::startDetached(QCoreApplication::applicationFilePath(), arguments);
              QApplication::quit();
            });
    connect(close_device_button_, &QPushButton::clicked,
            this, [this]() { closeDevice(); });
    connect(start_button_, &QPushButton::clicked, this, [this]() { startCapture(); });
    connect(stop_button_, &QPushButton::clicked, this, [this]() { stopCapture(); });
    connect(lidar_enabled_checkbox_, &QCheckBox::toggled,
            this, [this](bool enabled) {
              lidar_model_selector_->setEnabled(
                  enabled && client_.isOpen() && !worker_running_);
              if (!enabled) {
                lidar_status_label_->setText(
                    uiText("LiDAR disabled", "雷达未启用"));
              }
            });
    connect(lidar_point_size_spin_,
            QOverload<int>::of(&QSpinBox::valueChanged),
            this, [this](int size) {
              lidar_point_cloud_widget_->setPointSize(size);
              dataset_lidar_point_cloud_widget_->setPointSize(size);
              QSettings(QStringLiteral("DIBULI"),
                        QStringLiteral("PrismViewer"))
                  .setValue(QStringLiteral("lidar/point_size"), size);
            });
    connect(lidar_network_refresh_button_, &QPushButton::clicked,
            this, [this]() { startLidarNetworkOperation(LidarNetworkOperation::Read); });
    connect(lidar_network_apply_button_, &QPushButton::clicked,
            this, [this]() { startLidarNetworkOperation(LidarNetworkOperation::Save); });
    connect(lidar_network_discover_button_, &QPushButton::clicked,
            this, [this]() { startLidarNetworkOperation(LidarNetworkOperation::Discover); });
    connect(lidar_network_probe_button_, &QPushButton::clicked,
            this, [this]() { startLidarNetworkOperation(LidarNetworkOperation::Probe); });
    connect(host_time_sync_button_, &QPushButton::clicked,
            this, [this]() { startHostTimeSync(); });
    connect(system_upgrade_button_, &QPushButton::clicked,
            this, [this]() { startSystemUpgrade(); });
    wifi_hotspot_panel_->on_refresh =
        [this]() { startWifiHotspotOperation(std::nullopt); };
    wifi_hotspot_panel_->on_enable =
        [this]() { startWifiHotspotOperation(true); };
    wifi_hotspot_panel_->on_disable =
        [this]() { startWifiHotspotOperation(false); };
    device_info_panel_->on_refresh = [this]() { refreshDeviceInfo(); };
    device_info_panel_->on_refresh_versions =
        [this]() { refreshDeviceVersions(); };
    cors_panel_->on_connect =
        [this](const prism_viewer::cors::CorsConfiguration& configuration) {
          startCorsSession(configuration);
        };
    cors_panel_->on_disconnect = [this]() { stopCorsSession(); };
    cors_panel_->on_gnss_refresh =
        [this]() { startCameraEncodingOperation(std::nullopt, true); };
    cors_panel_->on_timesync = [this](std::optional<prism::TimeSyncPortMode> mode) {
      startTimeSyncModeOperation(mode);
    };
    cors_panel_->on_gnss_apply =
        [this](const prism::DeviceConfiguration& configuration) {
          startCameraEncodingOperation(configuration, true);
        };
    camera_exposure_panel_->on_refresh =
        [this]() {
          startCameraExposureOperation(std::nullopt, std::nullopt);
        };
    mixed_exposure_panel_->on_request=[this](uint8_t group,std::optional<prism::ExposureGroupConfiguration> value){
      startMixedExposureOperation(group,value);
    };
    native_camera_control_panel_->on_request =
        [this](const prism_viewer::NativeControlRequest& request) {
          startNativeCameraControlOperation(request);
        };
    camera_exposure_panel_->on_apply =
        [this](const prism::ExposureConfiguration& configuration,
               const prism::ExposureLimits& limits) {
          startCameraExposureOperation(configuration, limits);
        };
    camera_encoding_panel_->on_refresh =
        [this]() { startCameraEncodingOperation(std::nullopt, false); };
    camera_encoding_panel_->on_apply =
        [this](const prism::DeviceConfiguration& configuration) {
          startCameraEncodingOperation(configuration, false);
        };
    connect(log_button_, &QPushButton::clicked, this, [this]() {
      log_dialog_->show();
      log_dialog_->raise();
      log_dialog_->activateWindow();
    });
    connect(copy_log_button, &QPushButton::clicked, this, [this]() {
      QApplication::clipboard()->setText(log_text_->toPlainText());
    });
    connect(clear_log_button, &QPushButton::clicked,
            log_text_, &QPlainTextEdit::clear);
    connect(close_log_button, &QPushButton::clicked,
            log_dialog_, &QDialog::hide);
    connect(imu_selector_group_,
            QOverload<QAbstractButton*, bool>::of(
                &QButtonGroup::buttonToggled),
            this, [this](QAbstractButton* button, bool checked) {
              if (checked && imu_plot_ != nullptr) {
                imu_plot_->setSensor(imu_selector_group_->id(button));
              }
            });
    connect(imu_acceleration_unit_selector_,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
              if (index < 0) return;
              acceleration_unit_ = static_cast<AccelerationUnit>(
                  imu_acceleration_unit_selector_->itemData(index).toInt());
              QSettings(QStringLiteral("DIBULI"),
                        QStringLiteral("PrismViewer"))
                  .setValue(QStringLiteral("imu/acceleration_unit"),
                            unitTokenText(acceleration_unit_));
              updateImuTableUnitHeaders();
              refreshLatestImuTableValues();
              imu_plot_->setUnits(acceleration_unit_,
                                  angular_velocity_unit_);
              dataset_imu_plot_->setUnits(acceleration_unit_,
                                          angular_velocity_unit_);
            });
    connect(imu_angular_velocity_unit_selector_,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
              if (index < 0) return;
              angular_velocity_unit_ = static_cast<AngularVelocityUnit>(
                  imu_angular_velocity_unit_selector_->itemData(index)
                      .toInt());
              QSettings(QStringLiteral("DIBULI"),
                        QStringLiteral("PrismViewer"))
                  .setValue(QStringLiteral("imu/angular_velocity_unit"),
                            unitTokenText(angular_velocity_unit_));
              updateImuTableUnitHeaders();
              refreshLatestImuTableValues();
              imu_plot_->setUnits(acceleration_unit_,
                                  angular_velocity_unit_);
              dataset_imu_plot_->setUnits(acceleration_unit_,
                                          angular_velocity_unit_);
            });
    connect(imu_temperature_unit_selector_,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
              if (index < 0) return;
              temperature_unit_ = static_cast<TemperatureUnit>(
                  imu_temperature_unit_selector_->itemData(index).toInt());
              QSettings(QStringLiteral("DIBULI"),
                        QStringLiteral("PrismViewer"))
                  .setValue(QStringLiteral("imu/temperature_unit"),
                            unitTokenText(temperature_unit_));
              updateImuTableUnitHeaders();
              refreshLatestImuTableValues();
            });
    connect(imu_record_stop_button_, &QPushButton::clicked,
            this, [this]() { stopImuRecording(); });
    connect(dataset_open_button_, &QPushButton::clicked,
            this, [this]() { openRecordedDataset(); });
    connect(dataset_validate_button_, &QPushButton::clicked,
            this, [this]() { validateRecordedDataset(); });
    connect(dataset_metadata_toggle_button_, &QPushButton::toggled,
            this, [this](bool visible) {
              dataset_details_->setVisible(visible);
              dataset_metadata_toggle_button_->setText(
                  visible ? uiText("Hide Metadata", "隐藏 Metadata")
                          : uiText("Show Metadata", "显示 Metadata"));
            });
    connect(dataset_frame_slider_, &QSlider::valueChanged,
            this, [this](int frame) {
              // A manual seek invalidates all decode results from the old position.
              raw_dataset_min_generation_ = raw_dataset_generation_ + 1;
              showDatasetFrame(frame);
              if (!dataset_gnss_independent_view_ && !(dataset_raw8_ && raw_dataset_.ordinal_only) && frame >= 0 &&
                  static_cast<size_t>(frame) < dataset_frame_count_) {
                seekDatasetPlaybackToTimestamp(
                    datasetFrameTimestamp(size_t(frame)));
              }
              updateDatasetPlaybackControls();
              if (dataset_playback_active_) restartDatasetPlaybackClock();
            });
    connect(dataset_previous_frame_button_, &QPushButton::clicked, this,
            [this]() {
              if (dataset_current_frame_ > 0) {
                dataset_frame_slider_->setValue(dataset_current_frame_ - 1);
              }
            });
    connect(dataset_playback_button_, &QPushButton::clicked, this,
            [this]() {
              setDatasetPlaybackActive(!dataset_playback_active_);
            });
    connect(dataset_next_frame_button_, &QPushButton::clicked, this,
            [this]() {
              if (static_cast<size_t>(dataset_current_frame_ + 1) <
                  dataset_frame_count_) {
                dataset_frame_slider_->setValue(dataset_current_frame_ + 1);
              }
            });
    const auto jump_to_dataset_frame = [this]() {
      if (dataset_frame_count_ == 0u) return;
      // Clicking a button need not move focus from the spin box on macOS.
      // Commit the edited text just as Return does before reading the value.
      dataset_frame_jump_spin_->interpretText();
      const int frame = dataset_frame_jump_spin_->value() - 1;
      if (frame < 0 || static_cast<size_t>(frame) >= dataset_frame_count_) {
        return;
      }
      dataset_frame_slider_->setValue(frame);
    };
    connect(dataset_frame_jump_button_, &QPushButton::clicked, this,
            jump_to_dataset_frame);
    connect(dataset_frame_jump_spin_, &QSpinBox::editingFinished, this,
            jump_to_dataset_frame);
    connect(dataset_playback_timer_, &QTimer::timeout, this, [this]() {
      processDatasetPlaybackEvents();
    });
    connect(tabs_, &QTabWidget::tabBarClicked, this, [this](int index) {
      QWidget* page = tabs_->widget(index);
      const bool dataset_imu_page =
          page == imu_page_ && hasDatasetImuPlayback();
      const bool dataset_lidar_page =
          page == lidar_page_ && hasDatasetLidarPlayback();
      if (!client_.isOpen() && !dataset_imu_page && !dataset_lidar_page &&
          (page == camera_page_ || page == imu_page_ || page == lidar_page_ ||
           page == wifi_hotspot_panel_ || page == cors_panel_)) {
        const QString section =
            page == camera_page_
                ? uiText("Camera", "相机")
                : (page == imu_page_
                       ? QStringLiteral("IMU")
                       : (page == lidar_page_
                              ? QStringLiteral("LiDAR")
                              : (page == cors_panel_
                                     ? QStringLiteral("CORS / RTK")
                                     : uiText("Network", "网络"))));
        showOpenDeviceHint(section);
      }
    });
    connect(tabs_, &QTabWidget::currentChanged, this,
            [this](int) { updateVisualizationActivity(); });

    imu_ui_timer_ = new QTimer(this);
    imu_ui_timer_->setInterval(
        static_cast<int>(kImuUiFlushPeriod.count()));
    imu_ui_timer_->setTimerType(Qt::PreciseTimer);
    connect(imu_ui_timer_, &QTimer::timeout, this,
            [this]() { flushPendingImuUiUpdates(); });
    imu_ui_timer_->start();

    auto* recording_timer = new QTimer(this);
    recording_timer->setInterval(250);
    connect(recording_timer, &QTimer::timeout, this, [this]() {
      if (worker_running_) refreshCameraPresence();
      const auto generation = camera_preview_generation_.load(std::memory_order_acquire);
      if (camera_preview_enabled_.load(std::memory_order_acquire) &&
          grouped_preview_mailbox_.expire(generation, cameraMonotonicMs()))
        postGroupedPreview(generation);
      refreshRecordingControls(client_.isOpen(), worker_running_);
      enforceRecordingUsbLink();
      if(const auto raw=rawRecording();raw&&raw->status().closing&&dataset_recorder_.isActive())
        stopImuRecording(false);
      pollRawRecording();
      if (!dataset_recorder_.isActive()) return;
      if (!dataset_recorder_.pollError().empty()) {
        stopImuRecording();  // Stops recording, not the live capture.
      } else if (!rawRecordingActive() && dataset_recorder_.startupReady()) {
        const QString label = imu_record_status_label_->property("ready_text").toString();
        const auto warning=dataset_recorder_.cameraLoss().warning();
        if(!warning.isEmpty())showRecordingLossWarning(label,warning);
        else if (!label.isEmpty() && imu_record_status_label_->text() != label)
          imu_record_status_label_->setText(label);
      }
    });
    recording_timer->start();

    rtk_telemetry_timer_ = new QTimer(this);
    rtk_telemetry_timer_->setInterval(20);
    rtk_telemetry_timer_->setTimerType(Qt::PreciseTimer);
    connect(rtk_telemetry_timer_, &QTimer::timeout, this,
            [this]() { pollIdleRtkTelemetry(); });
    rtk_telemetry_timer_->start();

    // Four 5120x3072 B8G2 images share a 500 ms preview deadline. Keep
    // the two existing workers for other formats and wake two more for B8G2.
    for (size_t i = 0; i < camera_preview_workers_.size(); ++i) {
      camera_preview_workers_[i] = std::thread([this, i]() { cameraPreviewWorkerMain(i >= 2); });
    }
    updateVisualizationActivity();
    const auto arguments = QCoreApplication::arguments();
    const bool offline_self_test = std::any_of(arguments.begin(), arguments.end(),
        [](const QString& arg) { return arg.startsWith(QStringLiteral("--")) &&
                                      arg.endsWith(QStringLiteral("-self-test")); });
    if (!offline_self_test) refreshDeviceList();
  }

  ~MainWindow() override {
    raw_dataset_decoder_.reset();
    lidar_dataset_decoder_.reset();
    if (live_camera_zoom_dialog_ != nullptr) {
      live_camera_zoom_dialog_->on_selected_camera_changed = {};
      live_camera_zoom_dialog_->on_visibility_changed = {};
    }
    cors_session_.stop();
    stopWorker();
    stopCameraPreviewWorker();
    dataset_recorder_.stop();
    client_.closeDevice();
  }

  bool runRecordingUsbSelfTest() {
    // Exercise actual action state without opening a transport. Unknown-model
    // devices retain Upgrade/Close, but no capture/configuration commands.
    maintenance_only_ = true;
    refreshControlsForConnection(true);
    if (!system_upgrade_button_->isEnabled() || !close_device_button_->isEnabled() ||
        start_button_->isEnabled() || open_device_button_->isEnabled() ||
        open_network_button_->isEnabled() || host_time_sync_button_->isEnabled() ||
        camera_page_->isEnabled() || wifi_hotspot_panel_->isEnabled() || cors_panel_->isEnabled()) return false;
    startCapture();
    if (worker_running_) return false;
    refreshControlsForConnection(false);
    if (system_upgrade_button_->isEnabled() || close_device_button_->isEnabled()) return false;
    maintenance_only_ = false;
    refreshControlsForConnection(true);
    if (!start_button_->isEnabled() || !system_upgrade_button_->isEnabled()) return false;
    for (const auto* agent : {"", "1.3.1", "1.4.1", "1.4.2", "1.4.2-rc", "1.4.3", "1.4.2"}) {
      latest_device_versions_.agent = agent;
      latest_device_versions_valid_ = true;
      refreshControlsForConnection(true);
      const bool offered = latest_device_versions_.agent == "1.4.2";
      if (lidar_network_discover_button_->isHidden() == offered ||
          lidar_network_discover_button_->isEnabled() != offered ||
          !lidar_network_probe_button_->isEnabled() ||
          !lidar_network_apply_button_->isEnabled()) return false;
    }
    refreshControlsForConnection(false);
    refreshControlsForConnection(true);
    if (!lidar_network_discover_button_->isHidden() ||
        lidar_network_discover_button_->isEnabled()) return false;
    refreshControls();
    using Speed = prism::UsbLinkSpeed;
    const auto check_controls = [this](bool expected) {
      if (imu_record_start_button_->isEnabled() != expected) return false;
      for (auto* action : imu_record_start_button_->menu()->actions())
        if (action->isEnabled() != expected) return false;
      return imu_record_start_button_->toolTip().contains(QStringLiteral("USB 3"));
    };
    for (auto speed : {Speed::Unknown, Speed::UsbLowSpeed, Speed::UsbFullSpeed,
                       Speed::UsbHighSpeed, Speed::UsbSuperSpeed, Speed::UsbSuperSpeedPlus,
                       static_cast<Speed>(255)}) {
      recording_usb_gate_.observe(speed, std::chrono::steady_clock::now());
      refreshRecordingControls(true, true);
      const bool usb3 = speed == Speed::UsbSuperSpeed || speed == Speed::UsbSuperSpeedPlus;
      if (!check_controls(usb3)) return false;
      refreshRecordingControls(false, true);
      if (!check_controls(false)) return false;
      refreshRecordingControls(true, false);
      if (!check_controls(false)) return false;
    }
    recording_usb_gate_.reset();
    // Direct handlers cannot bypass a disabled button (both recording modes).
    worker_running_ = true;
    unsigned rejected = 0;
    for (auto mode : {DatasetRecordingMode::Full, DatasetRecordingMode::ImuOnly}) {
      try { startImuRecordingImpl(mode); }
      catch (const std::runtime_error&) { ++rejected; }
    }
    worker_running_ = false;
    // Exercise the real GUI link handler with an actual RAW writer. A lost
    // live link fails; an explicitly stopped writer can verify offline.
    QTemporaryDir temp;
    if(!temp.isValid())return false;
    for(bool explicitly_stopped:{false,true}){
      std::atomic<bool> entered{false},release{false};
      prism_viewer::dataset::Raw8RecordingOptions opt;
      opt.require_all_cameras=false;
      opt.before_verify=[&]{entered=true;const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(!release&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));};
      auto raw=std::make_shared<prism_viewer::dataset::Raw8Recorder>(prism_viewer::common::toFilesystemPath(temp.path()),opt);
      std::atomic_store(&raw_recorder_,raw);
      raw_aux_finalized_=true;
      if(explicitly_stopped){
        raw->finish();const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(!entered&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      enforceRecordingUsbLink();
      const auto error=raw->status().error;
      release=true;raw->finish();
      const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
      while(!raw->status().done&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));
      const auto status=raw->status();
      std::atomic_store(&raw_recorder_,std::shared_ptr<prism_viewer::dataset::Raw8Recorder>{});
      if(!status.done||status.complete!=explicitly_stopped||error.empty()!=explicitly_stopped)return false;
    }
    refreshControls();
    return rejected == 2;
  }

  bool runImageExportSelfTest(const QString& directory, const QString& parent, bool png) {
    loadRecordedDataset(directory, false);
    auto* action=png?dataset_export_png_action_:dataset_export_images_action_;
    if (!dataset_export_images_button_->isEnabled() || !action->isEnabled()) return false;
    const auto destination=QDir(parent).filePath(QFileInfo(directory).fileName()+
        (png?QStringLiteral("-png"):QStringLiteral("-images")));
    if(QFileInfo::exists(destination))return false;
    bool chose=false,reported=false;
    QTimer dialogs;
    connect(&dialogs,&QTimer::timeout,this,[&] {
      if(auto* chooser=qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
        if(!chose){chose=true;chooser->setDirectory(parent);QMetaObject::invokeMethod(chooser,"accept",Qt::QueuedConnection);}
      } else if(auto* message=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
        reported=message->icon()==QMessageBox::Information;message->accept();
      }
    });
    dialogs.start(30);action->trigger();dialogs.stop();
    return chose&&reported&&QFileInfo::exists(QDir(destination).filePath(QStringLiteral("export.json")));
  }

  bool runCommonExportSelfTest(const QString& directory, const QString& parent, bool cancel) {
    loadRecordedDataset(directory, false);
    if (!dataset_export_common_action_->isEnabled()) return false;
    const auto destination=QDir(parent).filePath(QFileInfo(directory).fileName()+QStringLiteral("-common"));
    if(QFileInfo::exists(destination))return false;
    bool chose=false,reported=false,cancelled=false;unsigned heartbeats=0;
    QTimer dialogs;
    connect(&dialogs,&QTimer::timeout,this,[&] {
      if(auto* chooser=qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
        if(!chose){chose=true;chooser->setDirectory(parent);QMetaObject::invokeMethod(chooser,"accept",Qt::QueuedConnection);}
      } else if(auto* message=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
        reported=message->icon()==QMessageBox::Information;message->accept();
      }
      if(directory_export_running_){++heartbeats;if(cancel&&!cancelled){cancelled=true;close();}}
    });
    dialogs.start(5);dataset_export_common_action_->trigger();dialogs.stop();
    const bool output=QFileInfo::exists(QDir(destination).filePath(QStringLiteral("export.json")));
    std::cout<<"common_export_heartbeat="<<heartbeats<<" cancelled="<<cancelled<<'\n';
    return chose&&heartbeats>0&&!directory_export_running_&&!rosbag_export_running_&&
        (cancel?(cancelled&&!output):(reported&&output));
  }

  bool runGnssPlaybackSelfTest(const QString& directory) {
    loadRecordedDataset(directory,false);
    if(dataset_metadata_only_ || dataset_playback_data_.gnss_observations.size()!=8) return false;
    tabs_->setCurrentWidget(dataset_page_);dataset_sensor_tabs_->setCurrentIndex(3);
    selectDatasetClock(3);
    auto* gga=dataset_gnss_view_->findChild<QLabel*>("gnssPosition");
    auto* rtk=dataset_gnss_view_->findChild<QLabel*>("rtkReceiverPosition");
    if(!gga||!rtk||dataset_sensor_tabs_->count()!=4||!dataset_playback_button_->isEnabled())return false;
    auto seek=[&](int index){dataset_gnss_seek_->setValue(index==0?1:0);dataset_gnss_seek_->setValue(index);};
    seek(1);if(!gga->text().contains("FLOAT"))return false;
    seek(2);if(!gga->text().contains("FIX"))return false;
    seek(3);if(gga->text().contains("Lat "))return false;
    seek(4);if(!rtk->text().contains("NARROW_FLOAT")||!rtk->text().contains("2400:200000"))return false;
    seek(5);if(!rtk->text().contains("NARROW_INT"))return false;
    seek(0);if(!gga->text().contains("SINGLE")||rtk->text().contains("NARROW_INT"))return false;
    const auto image_before=dataset_current_frame_;
    dataset_playback_button_->click();
    if(!dataset_playback_active_)return false;
    dataset_playback_anchor_wall_time_-=std::chrono::seconds(10);
    processDatasetPlaybackEvents();
    if(dataset_playback_active_||dataset_gnss_applied_!=8||dataset_gnss_seek_->value()!=7)return false;
    if(dataset_gnss_independent_view_&&dataset_current_frame_!=image_before)return false;
    seek(5);dataset_playback_button_->click();dataset_playback_button_->click();
    if(dataset_playback_active_)return false;
    const auto paused=dataset_playback_cursor_;processDatasetPlaybackEvents();
    if(paused!=dataset_playback_cursor_)return false;
    // Reload while the independent tab is already selected must reselect its clock.
    loadRecordedDataset(directory,false);dataset_sensor_tabs_->setCurrentIndex(3);selectDatasetClock(3);
    if(dataset_gnss_independent_view_!=dataset_playback_data_.gnss_independent)return false;
    seek(0);if(!gga->text().contains("SINGLE"))return false;
    if(const char* shot=std::getenv("PRISM_GNSS_PLAYBACK_SCREENSHOT")){
      show();QApplication::processEvents();grab().save(QString::fromUtf8(shot));
    }
    return true;
  }

  // Offline benchmark: long indexes with four 1.3M JPEG streams and native
  // IMU/LiDAR rates. Payloads are test-owned; no device is opened.
  bool runDatasetPerformanceSelfTest(const QString& directory, QString* report) {
    loadRecordedDataset(directory, false);
    if (dataset_frame_count_ != 2 || dataset_playback_data_.lidar_batches.empty() ||
        dataset_playback_data_.gnss_observations.empty()) return false;
    const auto root = toFilesystemPath(directory);
    QImage jpeg(1280, 1024, QImage::Format_RGB32);
    for (int y=0; y<jpeg.height(); ++y) for (int x=0; x<jpeg.width(); ++x)
      jpeg.setPixel(x,y,qRgb((x*17+y*3)%256,(x*7+y*11)%256,(x+y*13)%256));
    const QString jpeg_path=fromFilesystemPath(root/"performance.jpg");
    if (!jpeg.save(jpeg_path,"JPG",90)) return false;
    const auto jpeg_bytes=std::filesystem::file_size(root/"performance.jpg");
    // Two different offsets prevent the single-frame cache from hiding decode work.
    {std::ifstream in(root/"performance.jpg",std::ios::binary);
      std::vector<char> bytes((std::istreambuf_iterator<char>(in)),{});
      std::ofstream out(root/"performance.chunk",std::ios::binary);
      out.write(bytes.data(),bytes.size());out.write(bytes.data(),bytes.size());}
    auto lidar=dataset_playback_data_.lidar_batches.front();
    lidar.container_path=root/"performance.points";lidar.byte_offset=0;
    lidar.point_count=1143;lidar.byte_size=1143*16;lidar.model=1;
    {std::ofstream out(lidar.container_path,std::ios::binary);std::vector<char> bytes(lidar.byte_size,0);out.write(bytes.data(),bytes.size());}
    const auto gnss=dataset_playback_data_.gnss_observations.front();
    dataset_playback_data_={};dataset_camera_entries_={};
    constexpr uint64_t base=1700000000000000ULL, seconds=720;
    auto& data=dataset_playback_data_;
    for(size_t i=0;i<seconds*30;++i){
      const auto stamp=base+i*1000000/30;
      for(size_t c=0;c<4;++c){DatasetImageEntry e;e.absolute_path=fromFilesystemPath(root/"performance.chunk");
        e.timestamp_us=stamp;e.byte_offset=(i%2)*jpeg_bytes;e.byte_size=jpeg_bytes;e.exposure_us=1000;
        dataset_camera_entries_[c].push_back(e);}
      data.timeline.push_back({stamp,DatasetPlaybackEventType::CameraFrame,i});
    }
    for(size_t i=0;i<seconds*800;++i){DatasetPlaybackImuSample sample;sample.timestamp_us=base+i*1250;
      sample.acceleration_m_s2[2]=9.80665;data.onboard_imus[0].push_back(sample);
      data.timeline.push_back({sample.timestamp_us,DatasetPlaybackEventType::OnboardImu0,i});}
    for(size_t i=0;i<seconds*200;++i){DatasetPlaybackLidarImuSample sample;sample.timestamp_us=base+i*5000;
      data.lidar_imu_samples.push_back(sample);data.timeline.push_back({sample.timestamp_us,DatasetPlaybackEventType::LidarImu,i});}
    for(size_t i=0;i<seconds*175;++i){lidar.timestamp_us=base+i*1000000/175;lidar.batch_id=i;
      data.lidar_batches.push_back(lidar);data.timeline.push_back({lidar.timestamp_us,DatasetPlaybackEventType::LidarPoints,i});}
    for(size_t i=0;i<seconds*87;++i){auto row=gnss;row.timestamp_us=base+i*1000000/87;
      row.received_ms=i*1000/87;row.sequence=i+1;data.gnss_observations.push_back(row);
      data.timeline.push_back({row.timestamp_us,DatasetPlaybackEventType::GnssObservation,i});}
    std::stable_sort(data.timeline.begin(),data.timeline.end(),[](const auto& a,const auto& b){return a.timestamp_us<b.timestamp_us;});
    dataset_frame_count_=dataset_camera_entries_[0].size();
    dataset_frame_slider_->setRange(0,int(dataset_frame_count_-1));
    dataset_frame_jump_spin_->setRange(1,int(dataset_frame_count_));
    const int benchmark_tab=std::clamp(qEnvironmentVariableIntValue("PRISM_DATASET_BENCHMARK_TAB"),0,2);
    resize(1480,940);tabs_->setCurrentWidget(dataset_page_);dataset_sensor_tabs_->setCurrentIndex(benchmark_tab);show();
    const auto start=std::chrono::steady_clock::now();
    dataset_frame_slider_->setValue(650*30);
    const double seek_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    // Exercise a full visible IMU history, rather than a nearly empty chart.
    if(benchmark_tab==1) {
      dataset_imu_plot_->clear();
      for(size_t i=640*800;i<650*800;++i) {
        auto sample=makeDatasetImuSample(data.onboard_imus[0][i],i);
        sample.accel_mg[0]=int32_t(500*std::sin(double(i)*0.17));
        sample.gyro_mdps[1]=int32_t(2000*std::sin(double(i)*0.13));
        dataset_imu_plot_->appendSample(sample,std::chrono::steady_clock::time_point(std::chrono::microseconds(data.onboard_imus[0][i].timestamp_us)));
      }
      dataset_imu_plot_->setActive(true);
    }
    double max_heartbeat_ms=0;auto last=std::chrono::steady_clock::now();size_t beats=0;
    QTimer heartbeat;connect(&heartbeat,&QTimer::timeout,this,[&]{auto now=std::chrono::steady_clock::now();
      max_heartbeat_ms=std::max(max_heartbeat_ms,std::chrono::duration<double,std::milli>(now-last).count());last=now;++beats;});
    const auto presented_before=dataset_presented_frames_;
    heartbeat.start(10);dataset_playback_rate_=1;setDatasetPlaybackActive(true);
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(4);
    while(std::chrono::steady_clock::now()<until){QApplication::processEvents();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    setDatasetPlaybackActive(false);heartbeat.stop();
    const auto frame=dataset_current_frame_;
    const auto imu_cursor=dataset_playback_imu_counts_[0];
    const auto presented=dataset_presented_frames_-presented_before;
    // Rapid seek while a four-camera decode is still running. Only the newest
    // seek may be presented, with image metadata from that exact frame.
    for(int target:{int(dataset_frame_count_-1),0,12345})dataset_frame_slider_->setValue(target);
    const auto decode_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while((raw_dataset_ready_generation_!=raw_dataset_generation_ || lidar_dataset_requested_!=lidar_dataset_displayed_) && std::chrono::steady_clock::now()<decode_deadline){
      QApplication::processEvents();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    bool images_ok=dataset_displayed_frame_==12345 && raw_dataset_ready_generation_==raw_dataset_generation_ &&
        dataset_frame_label_->text().contains(describeDatasetTimestamp(datasetFrameTimestamp(12345)));
    for(const auto& image:dataset_images_)images_ok=images_ok && image.size()==QSize(1280,1024);
    const bool lidar_ok=lidar_dataset_requested_ && lidar_dataset_requested_==lidar_dataset_displayed_ &&
        dataset_lidar_point_cloud_widget_->pointCount()>0 && dataset_lidar_point_cloud_widget_->pointCount()<=120000 &&
        dataset_lidar_status_label_->text().contains(describeDatasetTimestamp(data.lidar_batches[*lidar_dataset_displayed_].timestamp_us));
    if(report)*report=QString("events=%1 camera_frames=%2 imu_samples=%3 seek_ms=%4 heartbeat_max_ms=%5 heartbeats=%6 played_frames=%7 imu_cursor=%8 presented=%9 async_seek=%10 tab=%11")
        .arg(data.timeline.size()).arg(dataset_frame_count_).arg(data.onboard_imus[0].size()).arg(seek_ms,0,'f',2)
        .arg(max_heartbeat_ms,0,'f',2).arg(beats).arg(frame-650*30).arg(imu_cursor).arg(presented).arg(images_ok).arg(benchmark_tab);
    // Keep machine-dependent latency in the report, not a brittle CI threshold.
    return beats>0 && frame>650*30 && presented>0 && images_ok && lidar_ok;
  }

  bool runDatasetPlaybackSelfTest(const QString& directory,
                                  QString* report) {
    loadRecordedDataset(directory, false);
    if (dataset_raw8_) {
      const auto root = toFilesystemPath(directory);
      bool ok = !dataset_metadata_only_ && dataset_frame_count_ != 0 &&
          dataset_playback_button_->isEnabled() && !dataset_export_rosbag_button_->isEnabled();
      for (size_t sensor=0; sensor<2; ++sensor)
        ok = dataset_playback_data_.onboard_imus[sensor].size() ==
            summarizeTumFile(root/("imu"+std::to_string(sensor)+".tum")).rows && ok;
      ok = dataset_playback_data_.lidar_batches.size() == summarizeTumFile(root/"lidar.tum").rows &&
          dataset_playback_data_.lidar_imu_samples.size() == summarizeTumFile(root/"lidar_imu.tum").rows && ok;
      if (!ok) { if (report) *report = dataset_summary_label_->text(); return false; }
      resize(1480, 940); tabs_->setCurrentWidget(dataset_page_); show();
      // Seek across dissimilar camera timelines while a decode is in flight.
      for (int frame : {int(dataset_frame_count_)-1, 0, int(dataset_frame_count_)/2})
        dataset_frame_slider_->setValue(frame);
      const auto wait = [this] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while ((raw_dataset_ready_generation_ != raw_dataset_generation_ || lidar_dataset_requested_ != lidar_dataset_displayed_) && std::chrono::steady_clock::now() < deadline) {
          QApplication::processEvents(); std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return raw_dataset_ready_generation_ == raw_dataset_generation_ && lidar_dataset_requested_ == lidar_dataset_displayed_;
      };
      ok = wait() && ok;
      dataset_frame_slider_->setValue(0);
      ok = wait() && ok;
      dataset_playback_rate_ = 8.0; setDatasetPlaybackActive(true);
      const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
      while (dataset_playback_active_ && std::chrono::steady_clock::now() < until) {
        QApplication::processEvents(); std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      ok = !dataset_playback_active_ && wait() && ok;
      for (size_t sensor=0; sensor<2; ++sensor)
        ok = dataset_playback_imu_counts_[sensor] == dataset_playback_data_.onboard_imus[sensor].size() && ok;
      ok = dataset_playback_lidar_imu_count_ == dataset_playback_data_.lidar_imu_samples.size() && ok;
      if (!dataset_playback_data_.lidar_batches.empty())
        ok = dataset_playback_lidar_points_ > 0 && dataset_lidar_point_cloud_widget_->pointCount() > 0 && ok;
      if (raw_dataset_.ordinal_only) ok = dataset_current_frame_ == 0 && ok;
      const size_t played_cursor = dataset_playback_cursor_;
      const size_t last = dataset_frame_count_ - 1;
      dataset_frame_jump_spin_->findChild<QLineEdit*>()->setText(QString::number(last+1));
      dataset_frame_jump_button_->click();
      ok = wait() && dataset_current_frame_ == int(last) && ok;
      if (raw_dataset_.ordinal_only) ok = dataset_playback_cursor_ == played_cursor && ok;
      for (size_t c=0;c<4;++c) {
        const bool present = raw_dataset_.display[last][c] >= 0;
        ok = (present != dataset_images_[c].isNull()) && ok;
        if (present) ok = dataset_images_[c].size() == (raw_dataset_.mixed?
            ((c==1||c==2)?QSize(4096,3072):QSize(1280,1024)):QSize(5120,3072)) && ok;
      }
      const QString screenshot = qEnvironmentVariable("PRISM_RAW_DATASET_SCREENSHOT");
      if (!screenshot.isEmpty()) { QApplication::processEvents(); ok = grab().save(screenshot) && ok; }
      if (report) *report = QStringLiteral("Profile dataset seek/play/pause/tail/async PASS=%1 steps=%2 frames=%3/%4/%5/%6 IMU=%7/%8 LiDAR=%9 LiDAR-IMU=%10 ordinal=%11")
          .arg(ok).arg(dataset_frame_count_).arg(raw_dataset_.cameras[0].size()).arg(raw_dataset_.cameras[1].size())
          .arg(raw_dataset_.cameras[2].size()).arg(raw_dataset_.cameras[3].size())
          .arg(dataset_playback_data_.onboard_imus[0].size()).arg(dataset_playback_data_.onboard_imus[1].size())
          .arg(dataset_playback_data_.lidar_batches.size()).arg(dataset_playback_data_.lidar_imu_samples.size())
          .arg(raw_dataset_.ordinal_only);
      setDatasetPlaybackActive(false); return ok;
    }
    const bool streams_loaded =
        dataset_frame_count_ == 2u &&
        dataset_playback_data_.onboard_imus[0].size() == 1u &&
        dataset_playback_data_.onboard_imus[1].size() == 1u &&
        dataset_playback_data_.lidar_batches.size() == 1u &&
        dataset_playback_data_.lidar_imu_samples.size() == 1u &&
        dataset_playback_data_.gnss_observations.size() == 1u &&
        !dataset_playback_data_.gnss_independent &&
        activeDatasetTimeline().size() == 7u;

    bool events_dispatched = streams_loaded;
    if (events_dispatched) {
      resetDatasetPlaybackVisualization();
      dataset_playback_cursor_ = 0u;
      for (const auto& event : activeDatasetTimeline()) {
        events_dispatched = dispatchDatasetPlaybackEvent(event) &&
                            events_dispatched;
      }
      dataset_playback_cursor_ = activeDatasetTimeline().size();
      updateDatasetPlaybackPositionLabel();
    }

    bool frame_jump_ok = streams_loaded &&
                         dataset_frame_jump_spin_->minimum() == 1 &&
                         dataset_frame_jump_spin_->maximum() == 2 &&
                         dataset_frame_jump_spin_->isEnabled() &&
                         dataset_frame_jump_button_->isEnabled();
    if (frame_jump_ok) {
      dataset_frame_jump_spin_->setValue(1);
      dataset_frame_jump_button_->click();
      frame_jump_ok = dataset_current_frame_ == 0 &&
                      dataset_frame_slider_->value() == 0 &&
                      dataset_frame_jump_spin_->value() == 1;
      // Leave typed text uncommitted: the button must work without Return.
      dataset_frame_jump_spin_->findChild<QLineEdit*>()->setText(QStringLiteral("2"));
      frame_jump_ok = frame_jump_ok && dataset_frame_jump_spin_->value() == 1;
      dataset_frame_jump_button_->click();
      frame_jump_ok = frame_jump_ok && dataset_current_frame_ == 1 &&
                      dataset_frame_slider_->value() == 1 &&
                      dataset_frame_jump_spin_->value() == 2;
    }

    const auto lidar_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(lidar_dataset_requested_!=lidar_dataset_displayed_ && std::chrono::steady_clock::now()<lidar_deadline) {
      QApplication::processEvents();std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const bool imu_rendered =
        events_dispatched && dataset_playback_imu_counts_[0] == 1u &&
        dataset_playback_imu_counts_[1] == 1u &&
        imu_table_->item(0, 1)->text() == QStringLiteral("1") &&
        imu_table_->item(1, 1)->text() == QStringLiteral("1") &&
        imu_table_->item(0, 4)->text() != QStringLiteral("-") &&
        imu_table_->item(1, 7)->text() != QStringLiteral("-");
    const bool lidar_rendered =
        events_dispatched && dataset_playback_lidar_points_ == 2u &&
        lidar_point_cloud_widget_->pointCount() == 2u &&
        dataset_playback_lidar_imu_count_ == 1u &&
        lidar_imu_playback_label_->text().contains(QStringLiteral("1/1"));
    const bool overview_rendered =
        events_dispatched && dataset_imu_plot_->sampleCount(0) == 1u &&
        dataset_imu_plot_->sampleCount(1) == 1u &&
        dataset_imu_status_label_->text().contains(QStringLiteral("1/1")) &&
        dataset_lidar_point_cloud_widget_->pointCount() == 2u &&
        dataset_lidar_status_label_->text() == lidar_status_label_->text() &&
        dataset_lidar_imu_status_label_->text().contains(
            QStringLiteral("1/1"));
    auto* rtk_position =
        cors_panel_->findChild<QLabel*>(QStringLiteral("rtkRawPosition"));
    auto* rtk_confidence =
        cors_panel_->findChild<QLabel*>(QStringLiteral("rtkConfidence"));
    const bool retired_rtk_absent =
        rtk_position == nullptr && rtk_confidence == nullptr &&
        cors_panel_->findChild<QLabel*>(QStringLiteral("rtkPosition")) == nullptr;
    const bool pages_available =
        imu_page_->isEnabled() && lidar_page_->isEnabled() &&
        imu0_selector_->isEnabled() && imu1_selector_->isEnabled() &&
        dataset_playback_button_->isEnabled();
    // All streams advance on the shared timeline even while Camera is selected.
    // Switching views must neither reset the data nor move a paused playback.
    const auto cursor_before_switch = dataset_playback_cursor_;
    const auto frame_before_switch = dataset_current_frame_;
    const auto rate_before_switch = dataset_playback_rate_;
    const auto counts_before_switch = dataset_playback_imu_counts_;
    const auto position_before_switch = dataset_playback_position_label_->text();
    bool tab_switch_ok = dataset_sensor_tabs_->count() == 4;
    tabs_->setCurrentWidget(dataset_page_);
    for (int tab : {1, 2, 3, 0}) {
      dataset_sensor_tabs_->setCurrentIndex(tab);
      tab_switch_ok = tab_switch_ok &&
          dataset_playback_cursor_ == cursor_before_switch &&
          dataset_current_frame_ == frame_before_switch &&
          dataset_playback_rate_ == rate_before_switch &&
          dataset_playback_imu_counts_ == counts_before_switch &&
          dataset_playback_position_label_->text() == position_before_switch &&
          !dataset_playback_active_ &&
          dataset_imu_plot_->sampleCount(0) == 1u &&
          dataset_imu_plot_->sampleCount(1) == 1u &&
          dataset_lidar_point_cloud_widget_->pointCount() == 2u;
    }
    const auto expected_model = toQString(prism_viewer::dataset::readDatasetIdentity(toFilesystemPath(directory)).model);
    bool models_ok = dataset_summary_label_->text().contains(expected_model);
    {
      // Test-owned fixture: model-only loading must clear any previous timeline.
      const auto model_root = toFilesystemPath(directory) / "model-only-fixture";
      std::filesystem::create_directories(model_root);
      { std::ofstream info(model_root / "dataset.info");
        info << "format=prism-raw8-dataset-v1\ndevice_model=415RSV0\ncodec=raw8-rice-lossless\n"; }
      loadRecordedDataset(fromFilesystemPath(model_root), false);
      models_ok = models_ok && dataset_metadata_only_ && dataset_frame_count_ == 0 &&
          activeDatasetTimeline().empty() &&
          dataset_summary_label_->text().contains(QStringLiteral("415RSV0")) &&
          !dataset_playback_button_->isEnabled() && !dataset_export_rosbag_button_->isEnabled();
      loadRecordedDataset(directory, false);
      models_ok = models_ok && !dataset_metadata_only_ &&
          dataset_summary_label_->text().contains(expected_model);
    }
    const bool success = models_ok && streams_loaded && events_dispatched && imu_rendered &&
                         lidar_rendered && overview_rendered && retired_rtk_absent &&
                         pages_available && tab_switch_ok && frame_jump_ok;
    if (report != nullptr) {
      *report = QStringLiteral(
                    "streams=%1 dispatch=%2 imu=%3 lidar=%4 overview=%5 "
                    "retired_rtk_absent=%6 pages=%7 frame_jump=%8 events=%9 points=%10 "
                    "tab_switch=%11")
                    .arg(streams_loaded ? QStringLiteral("PASS")
                                        : QStringLiteral("FAIL"))
                    .arg(events_dispatched ? QStringLiteral("PASS")
                                           : QStringLiteral("FAIL"))
                    .arg(imu_rendered ? QStringLiteral("PASS")
                                      : QStringLiteral("FAIL"))
                    .arg(lidar_rendered ? QStringLiteral("PASS")
                                         : QStringLiteral("FAIL"))
                    .arg(overview_rendered ? QStringLiteral("PASS")
                                            : QStringLiteral("FAIL"))
                    .arg(retired_rtk_absent ? QStringLiteral("PASS")
                                      : QStringLiteral("FAIL"))
                    .arg(pages_available ? QStringLiteral("PASS")
                                         : QStringLiteral("FAIL"))
                    .arg(frame_jump_ok ? QStringLiteral("PASS")
                                       : QStringLiteral("FAIL"))
                    .arg(activeDatasetTimeline().size())
                    .arg(dataset_playback_lidar_points_)
                    .arg(tab_switch_ok ? QStringLiteral("PASS")
                                       : QStringLiteral("FAIL"));
    }
    return success;
  }

  bool runImuPlotWindowSelfTest(QString* report) {
    dataset_imu_plot_->clear();
    dataset_imu_plot_->setActive(true);
    prism::ImuSample sample;
    sample.sensor_id = 0u;
    constexpr size_t kSampleCount = 8001u;
    constexpr int64_t kSamplePeriodMicroseconds = 1250;
    for (size_t index = 0u; index < kSampleCount; ++index) {
      sample.accel_mg[0] = static_cast<int32_t>(index);
      sample.accel_mg[1] = -static_cast<int32_t>(index);
      sample.accel_mg[2] = 1000;
      sample.gyro_mdps[0] = static_cast<int32_t>(index);
      sample.gyro_mdps[1] = -static_cast<int32_t>(index);
      sample.gyro_mdps[2] = 0;
      const auto recorded_time = std::chrono::steady_clock::time_point(
          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
              std::chrono::microseconds(
                  static_cast<int64_t>(index) *
                  kSamplePeriodMicroseconds)));
      dataset_imu_plot_->appendSample(sample, recorded_time);
    }
    dataset_imu_plot_->setSensor(0);
    auto* acceleration_plot =
        dataset_imu_plot_->findChild<prism_viewer::ui::ImuTraceView*>(
            QStringLiteral("datasetImuAccelerationPlot"));
    const QList<QPointF>* trace = acceleration_plot
        ? &acceleration_plot->series(0) : nullptr;
    const bool retention_ok =
        dataset_imu_plot_->sampleCount(0) == kSampleCount &&
        dataset_imu_plot_->sampleSpanSeconds(0) >= 9.999;
    const bool rendering_ok =
        trace != nullptr && trace->count() > 0 && trace->count() <= 2400 &&
        trace->at(0).x() <= -9.99 &&
        trace->at(trace->count() - 1).x() >= -0.01;
    // Exercise the actual live/replay owner, not just the painter: unit changes
    // must recalculate the samples/range and leave manual zoom mode.
    auto* gyro_plot =
        dataset_imu_plot_->findChild<prism_viewer::ui::ImuTraceView*>(
            QStringLiteral("datasetImuGyroscopePlot"));
    bool units_ok = acceleration_plot && gyro_plot && rendering_ok;
    if (units_ok) {
      dataset_imu_plot_->setUnits(AccelerationUnit::MilliGravity,
                                 AngularVelocityUnit::MilliDegreesPerSecond);
      units_ok = std::abs(acceleration_plot->series(2).front().y() - 1000.0) < 1e-6 &&
                 std::abs(acceleration_plot->yRange().maximum - 8000.0) < 1e-6 &&
                 std::abs(gyro_plot->yRange().maximum - 8000.0) < 1e-6;
      const QPointF center = acceleration_plot->rect().center();
      QWheelEvent zoom_event(center, acceleration_plot->mapToGlobal(center.toPoint()),
                             QPoint(), QPoint(0, 120), Qt::NoButton,
                             Qt::NoModifier, Qt::NoScrollPhase, false);
      QApplication::sendEvent(acceleration_plot, &zoom_event);
      dataset_imu_plot_->setUnits(AccelerationUnit::MetresPerSecondSquared,
                                 AngularVelocityUnit::RadiansPerSecond);
      units_ok = units_ok &&
          std::abs(acceleration_plot->series(2).front().y() - 9.80665) < 1e-6 &&
          std::abs(acceleration_plot->xRange().span() - 10.0) < 1e-6 &&
          std::abs(gyro_plot->yRange().maximum - 8.0 *
              prism_viewer::imu_units::kRadiansPerDegree) < 1e-6;
      dataset_imu_plot_->setUnits(
          prism_viewer::imu_units::kDefaultAccelerationUnit,
          prism_viewer::imu_units::kDefaultAngularVelocityUnit);
    }
    if (report != nullptr) {
      *report = QStringLiteral("retention=%1 rendering=%2 samples=%3 "
                              "span=%4 rendered=%5 units=%6")
                    .arg(retention_ok ? QStringLiteral("PASS")
                                      : QStringLiteral("FAIL"))
                    .arg(rendering_ok ? QStringLiteral("PASS")
                                      : QStringLiteral("FAIL"))
                    .arg(dataset_imu_plot_->sampleCount(0))
                    .arg(dataset_imu_plot_->sampleSpanSeconds(0), 0, 'f', 3)
                    .arg(trace == nullptr ? 0 : trace->count())
                    .arg(units_ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"));
    }
    dataset_imu_plot_->setActive(false);
    dataset_imu_plot_->clear();
    return retention_ok && rendering_ok && units_ok;
  }

  void applyProfileGpuFault(unsigned camera,const QString& message) {
    if(camera>=4)return;
    profile_preview_fault_[camera]=message;latest_camera_images_[camera]=QImage();
    setProfileMetaRow(camera, message);
    latest_camera_full_resolution_[camera] = false;
    if (live_camera_zoom_dialog_->isVisible())
      live_camera_zoom_dialog_->setImageSet(latest_camera_images_,
          live_camera_zoom_dialog_->selectedCamera(), message,
          latest_camera_full_resolution_);
    image_labels_[camera]->clearImage(message);frame_labels_[camera]->setStats(message);
    frame_labels_[camera]->setStyleSheet(QStringLiteral("color: #b42318;"));
  }

  void configureCameraTools(prism::DeviceModel model) {
    const bool profile = prism_viewer::usesProfileCapture(model);
    const bool native = model == prism::DeviceModel::Prism415RSV0;
    const bool mixed=model==prism::DeviceModel::Prism21312V0;
    camera_stream_pages_->setCurrentIndex(profile && !mixed ? 1 : 0);
    camera_encoding_panel_->setMixed21312(mixed);
    camera_encoding_panel_->setEnabled(!profile || mixed);
    camera_exposure_panel_->setDeviceModel(model);
    camera_exposure_panel_->setVisible(!native&&!mixed);
    mixed_exposure_panel_->setVisible(mixed);
    native_camera_control_panel_->setVisible(native);
    if (auto* scroll = findChild<QScrollArea*>(QStringLiteral("cameraExposureScrollArea"))) {
      // Fonts and styled controls give the mixed panel a larger minimum on
      // Windows. Reserve its measured content width, plus the scroll bar and
      // tab frame, instead of clipping a fixed-width sidebar.
      mixed_exposure_panel_->ensurePolished();
      const int content_width = mixed
          ? std::max(360, mixed_exposure_panel_->minimumSizeHint().width()) : 360;
      camera_tools_->setMinimumWidth(content_width + scroll->verticalScrollBar()->sizeHint().width() + 8);
    }
    raw_stream_description_->setText(native ? uiText(
        "Format: original RAW8\nTrigger: external\nCapture request: 2 FPS\nMeasured rate is shown with each image.",
        "格式：原始 RAW8\n触发：外触发\n采集请求：2 FPS\n实测帧率显示在各路图像旁。") : uiText(
        "Profile camera stream. Native format and measured rate are shown with each image.",
        "产品相机流。原生格式与实测帧率显示在各路图像旁。"));
    // The same three tabs and default page apply to every product. Never
    // expose the JPEG/FPS write path for the all-RAW 415 profile.
    camera_tools_->setCurrentIndex(0);
  }

  bool runCameraToolsSelfTest(const QString& screenshot_prefix) {
    tabs_->setCurrentWidget(camera_page_);
    bool ok = camera_tools_->count() == 3;
    const QStringList titles{uiText("Stream", "相机流"), uiText("Exposure", "曝光"), uiText("Metadata", "元数据")};
    for (int i = 0; i < titles.size(); ++i)
      ok = ok && camera_tools_->tabText(i) == titles[i] && camera_tools_->isTabEnabled(i);
    // Exercise repeated product switches using the real setup path, without
    // enumerating hardware or opening a transport.
    for (auto model : {prism::DeviceModel::Prism415RSV0, prism::DeviceModel::Prism413GSV0,
                       prism::DeviceModel::Prism413GSV0Mono, prism::DeviceModel::Prism21312V0,
                       prism::DeviceModel::Prism415RSV0}) {
      configureCameraTools(model);
      const bool native = model == prism::DeviceModel::Prism415RSV0;
      const bool profile = prism_viewer::usesProfileCapture(model);
      const bool editable_stream = !profile || model==prism::DeviceModel::Prism21312V0;
      QApplication::processEvents();
      ok = ok && camera_tools_->currentIndex() == 0 && camera_stream_pages_->currentIndex() == (editable_stream ? 0 : 1)
          && camera_encoding_panel_->isEnabled() == editable_stream
          && camera_encoding_panel_->isVisible() == editable_stream;
      camera_tools_->setCurrentIndex(1);
      QApplication::processEvents();
      ok = ok && native_camera_control_panel_->isVisible() == native
          && camera_exposure_panel_->isVisible() == (!native&&model!=prism::DeviceModel::Prism21312V0)
          && mixed_exposure_panel_->isVisible() == (model==prism::DeviceModel::Prism21312V0);
      if (native) {
        prism::CameraControlIdleStatus idle;
        for (auto& c : idle.requested) c.manual_rows = 1024;
        native_camera_control_panel_->setAvailability(true, false, false);
        native_camera_control_panel_->setIdle(idle);
      }
      QApplication::processEvents();
      const auto* exposure_scroll = findChild<QScrollArea*>(QStringLiteral("cameraExposureScrollArea"));
      ok = ok && exposure_scroll && exposure_scroll->horizontalScrollBar()->maximum() == 0;
      std::cout << "camera_tools model=" << static_cast<unsigned>(model)
                << " sidebar=" << camera_tools_->width()
                << " native-min=" << native_camera_control_panel_->minimumSizeHint().width()
                << " legacy-min=" << camera_exposure_panel_->minimumSizeHint().width()
                << " mixed-min=" << mixed_exposure_panel_->minimumSizeHint().width()
                << " viewport=" << (exposure_scroll ? exposure_scroll->viewport()->width() : -1)
                << " horizontal-overflow=" << (exposure_scroll ? exposure_scroll->horizontalScrollBar()->maximum() : -1)
                << " ok=" << ok << '\n';
      if (!screenshot_prefix.isEmpty() && model != prism::DeviceModel::Prism21312V0) {
        QApplication::processEvents();
        const auto name = QString::fromLatin1(prism::deviceModelName(model));
        ok = camera_tools_->grab().save(screenshot_prefix + name + QStringLiteral("-exposure.png")) && ok;
        camera_tools_->setCurrentIndex(0);
        QApplication::processEvents();
        ok = camera_tools_->grab().save(screenshot_prefix + name + QStringLiteral("-stream.png")) && ok;
      }
    }
    native_camera_control_panel_->clear();
    std::cout << "camera_tools_ui_self_test=" << (ok ? "PASS" : "FAIL") << '\n';
    return ok;
  }

  bool runProfileRecordingSelfTest(const QString& directory,unsigned fps,bool mixed) {
    using namespace prism_viewer::dataset;
    const auto input=loadRaw8Dataset(toFilesystemPath(directory));
    if(input.mixed!=mixed)return false;
    QTemporaryDir output;
    if(!output.isValid())return false;
    prism::DeviceInfo info;
    info.device_model=mixed?prism::DeviceModel::Prism21312V0:prism::DeviceModel::Prism415RSV0;
    info.product_serial="profile-recorder-ui-serial";
    capture_model_.store(info.device_model);
    // Exercise the recording button's actual session constructor at supported
    // capture rates. Viewer must not inherit the on-device TF rate limit.
    info.camera_fps=fps;
    startProfileRecordingSession(output.path(),info);
    const auto raw=rawRecording();if(!raw)return false;
    std::vector<DatasetImageEntry> entries;
    for(const auto& lane:input.cameras)entries.insert(entries.end(),lane.begin(),lane.end());
    std::stable_sort(entries.begin(),entries.end(),[](const auto& a,const auto& b){return a.timestamp_us<b.timestamp_us;});
    uint32_t transfer=UINT32_MAX-12;
    std::array<uint64_t,4> counts{};
    for(const auto& e:entries){
      QFile f(e.absolute_path);
      if(!f.open(QIODevice::ReadOnly)||!f.seek(e.byte_offset))return false;
      const auto bytes=f.read(e.byte_size);if(bytes.size()!=e.byte_size)return false;
      prism::capture::ProfileImage image;
      image.camera=e.camera;image.format=e.raw8?input.raw_format:2;
      image.width=e.raw8?(mixed?4096:5120):1280;image.height=e.raw8?3072:1024;
      image.frame_id=transfer++;image.timestamp_us=e.timestamp_us;
      image.encoded.assign(bytes.begin(),bytes.end());raw->append(image);
      const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
      ++counts[e.camera];
      while(!raw->status().closing&&raw->status().frames[e.camera]<counts[e.camera]&&std::chrono::steady_clock::now()<end)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if(raw->status().closing||raw->status().frames[e.camera]!=counts[e.camera])return false;
    }
    for(unsigned c=0;c<2;++c)for(unsigned n=0;n<4;++n){
      prism::ImuSample s;s.sensor_id=c;s.format=2;s.sample_id=uint16_t(65534+n);
      s.timestamp_us=1000000+n*1250;s.accel_mg={0,0,1000};s.gyro_mdps={1000,0,0};
      dataset_recorder_.appendImu(s);raw->appendImu(s);
    }
    const std::array<uint8_t,6> rtcm{{0xd3,0,0,0x47,0xea,0x4b}};
    prism::RoverRtcmChunkView chunk;chunk.version=1;chunk.sequence=1;chunk.flags=1;
    chunk.data=rtcm.data();chunk.data_size=rtcm.size();dataset_recorder_.appendRoverRtcm(chunk);
    prism::GnssObservations gnss;gnss.session=7;gnss.cursor=1;gnss.device_monotonic_ms=1234;
    gnss.records.push_back({1,1234,"$GNGGA,120000.100,3110.00000,N,12130.00000,E,5,15,1.2,20,M,10,M,,*43"});
    dataset_recorder_.appendGnss(gnss,std::chrono::steady_clock::now());
    stopImuRecording(false);
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    while(!raw->status().done&&std::chrono::steady_clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto status=raw->status();
    if(!status.complete||!status.error.empty()||!raw_aux_finalized_||!raw_aux_error_.empty()||
        status.frames!=counts||status.imu_samples!=std::array<uint64_t,2>{4,4}){
      std::cerr<<"profile recorder failed: "<<status.error<<" / "<<raw_aux_error_<<'\n';return false;
    }
    const auto got=loadRaw8Dataset(status.root);
    if(got.mixed!=mixed||got.raw_format!=input.raw_format||!validateRaw8Dataset(status.root,{},{}).valid)return false;
    for(unsigned c=0;c<4;++c){
      if(got.cameras[c].size()!=input.cameras[c].size())return false;
      for(size_t n=0;n<got.cameras[c].size();++n){
        const auto& a=got.cameras[c][n];const auto& b=input.cameras[c][n];
        if(a.frame_id!=b.frame_id||a.timestamp_us!=b.timestamp_us||a.trigger_sequence!=b.trigger_sequence||
            a.exposure_us!=b.exposure_us||a.gain_x1024!=b.gain_x1024)return false;
      }
      const auto name=QStringLiteral("camera%1%2").arg(c).arg(!mixed||c==1||c==2?QStringLiteral(".pr8-stream"):QStringLiteral(".mjpg-stream"));
      QFile a(QDir(directory).filePath(name)),b(QDir(fromFilesystemPath(status.root)).filePath(name));
      if(!a.open(QIODevice::ReadOnly)||!b.open(QIODevice::ReadOnly)||a.readAll()!=b.readAll())return false;
    }
    for(const auto* name:{"dataset.info","streams.info"}){
      QFile f(fromFilesystemPath(status.root/name));if(!f.open(QIODevice::ReadOnly))return false;
      const auto text=f.readAll();
      if(!text.contains(mixed?"device_model=21312V0\n":"device_model=415RSV0\n")||!text.contains("device_serial=profile-recorder-ui-serial\n")||!text.contains("complete=1\n"))return false;
    }
    QFile rtcm_file(fromFilesystemPath(status.root/"rover_rtcm.bin"));
    if(!rtcm_file.open(QIODevice::ReadOnly)||rtcm_file.readAll()!=QByteArray(reinterpret_cast<const char*>(rtcm.data()),int(rtcm.size())))return false;
    QFile gnss_file(fromFilesystemPath(status.root/"gnss_observations.bin"));
    if(!gnss_file.open(QIODevice::ReadOnly)||!gnss_file.readAll().contains("GNGGA"))return false;
    loadRecordedDataset(fromFilesystemPath(status.root),false);
    if(dataset_metadata_only_||dataset_playback_data_.onboard_imus[0].size()!=4||
        dataset_playback_data_.onboard_imus[1].size()!=4||!hasDatasetImuPlayback()||
        hasDatasetLidarPlayback()||!dataset_playback_button_->isEnabled())return false;
    std::cout<<"PASS profile recording model="<<prism::deviceModelName(info.device_model)
             <<" fps="<<fps<<" raw_format="<<unsigned(got.raw_format)<<" frames="<<entries.size()
             <<" byte-identical streams, metadata, serial, IMUs, GNSS/RTCM and replay\n";
    return true;
  }

  bool runProfileLiveMetadataSelfTest(const QString& directory,bool mixed) {
    resetUi();
    tabs_->setCurrentWidget(camera_page_);
    camera_tools_->setCurrentWidget(meta_text_->parentWidget());
    updateVisualizationActivity();
    const auto data=prism_viewer::dataset::loadRaw8Dataset(toFilesystemPath(directory));
    if (data.mixed!=mixed) return false;
    // 415 fixtures contain complete four-camera trigger groups. Feed the
    // normal preview workers at the 2 FPS capture cadence, including grouping.
    size_t groups=mixed?1:data.cameras[0].size();
    for(const auto& lane:data.cameras)groups=std::min(groups,lane.size());
    if(!groups)return false;
    const auto start=std::chrono::steady_clock::now();
    for(size_t n=0;n<groups;++n) {
      while(std::chrono::steady_clock::now()<start+std::chrono::milliseconds(500*n)) {
        QApplication::processEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      for(unsigned c=0;c<4;++c) {
        const auto& e=data.cameras[c][n];
        QFile file(e.absolute_path);
        if(!file.open(QIODevice::ReadOnly)||!file.seek(e.byte_offset))return false;
        const auto bytes=file.read(e.byte_size);
        if(bytes.size()!=e.byte_size)return false;
        CameraPreviewJob job;
        job.independent_image=true;
        if(mixed)job.raw_group_mask=0x06;
        job.formats[c]=e.raw8?data.raw_format:2;
        job.jpeg[c].assign(bytes.begin(),bytes.end());
        job.group_key=prism_viewer::ui::rawPreviewGroupHint(job.jpeg[c],c,job.formats[c]);
        job.stats[c]=QStringLiteral("test");
        job.generation=camera_preview_generation_.load();
        job.received_frame_sets=4*n+c+1;
        job.frame_id=e.frame_id;
        job.maximum_preview_size=QSize(camera_preview_width_.load(),camera_preview_height_.load());
        camera_lane_progress_.receive(uint8_t(1u<<c),job.received_frame_sets,cameraMonotonicMs());
        enqueueCameraPreview(std::move(job));
      }
    }
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(6);
    do {
      QApplication::processEvents();
      if (std::all_of(profile_preview_latest_sequence_.begin(),profile_preview_latest_sequence_.end(),
                      [groups](uint64_t seq){return seq>4*(groups-1);}) && !profile_meta_timer_->isActive()) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while (std::chrono::steady_clock::now()<deadline);
    for (unsigned c=0;c<4;++c) {
      const auto& e=data.cameras[c][groups-1];
      std::cout<<"preview cam="<<c<<" rendered="<<profile_preview_rendered_[c]<<"/"<<groups<<'\n';
      const QString expected=profileFrameText(prism_viewer::ProfileFrameMetadata{
          e.timing_mode,e.timestamp_us,e.frame_id,e.exposure_us,e.gain_x1024,e.trigger_sequence});
      if (latest_camera_images_[c].isNull() || !frame_labels_[c]->text().contains(expected) ||
          !meta_text_->toPlainText().contains(uiText("Camera %1\n%2","相机 %1\n%2").arg(c).arg(expected))) return false;
    }
    std::cout<<meta_text_->toPlainText().toStdString()<<'\n';
    resetUi();
    return meta_text_->toPlainText().isEmpty();
  }

  bool runGroupedPreviewSelfTest(const QString& screenshot) {
    tabs_->setCurrentWidget(camera_page_);
    const auto settle=[] {
      for(int n=0;n<4;++n){QApplication::processEvents();QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);}
    };
    bool ok=true;
    const auto no_group_notice=[&] {
      const auto log=log_text_->toPlainText();
      return !findChild<QLabel*>(QStringLiteral("cameraGroupWarning"))&&
          !log.contains(QStringLiteral("Preview warning ("))&&
          !log.contains(QStringLiteral("预览警告（累计"));
    };
    const auto begin=[&](uint32_t group,uint64_t stamp,bool raw=true) {
      const auto generation=camera_preview_generation_.load();
      auto arrival=grouped_preview_mailbox_.arrive({group,stamp,raw},generation,15,cameraMonotonicMs());
      if(arrival.post)postGroupedPreview(generation);
      return arrival.token;
    };
    const auto lane=[&](uint64_t token,uint32_t group,uint64_t stamp,unsigned camera,bool raw=true,int width=8) {
      DecodedCameraPreviewJob d;
      d.generation=camera_preview_generation_.load();d.group_token=token;
      d.group_key=prism_viewer::ui::PreviewGroupKey{group,stamp,raw};
      d.independent_image=raw;d.frame_id=group*4+camera;
      d.received_frame_sets=group*4+camera+1;d.is_raw[camera]=raw;
      d.metadata[camera]=prism_viewer::ProfileFrameMetadata{4,stamp,group+camera*100,1000,1024,group};
      d.stats[camera]=QStringLiteral("fixture");
      d.images[camera]=QImage(width,8,QImage::Format_RGB32);
      d.images[camera].fill(qRgb(group,camera,30));
      d.full_resolution[camera]=true;
      camera_lane_progress_.receive(uint8_t(1u<<camera),d.received_frame_sets,cameraMonotonicMs());
      publishDecodedCameraPreview(std::move(d));
    };
    for(bool raw:{false,true}) {
      resetUi();
      auto first=begin(1,raw?1000:0,raw);
      for(unsigned c:{3u,0u,2u}){lane(first,1,raw?1000:0,c,raw);settle();}
      ok=ok&&profile_preview_rendered_==std::array<uint64_t,4>{};
      lane(first,1,raw?1000:0,1,raw);settle();
      ok=ok&&profile_preview_rendered_==std::array<uint64_t,4>{1,1,1,1}&&no_group_notice()&&
          latest_camera_frame_id_==1;
      for(unsigned c=0;c<4;++c) {
        ok=ok&&!latest_camera_images_[c].isNull()&&latest_camera_images_[c].pixel(0,0)==qRgb(1,c,30);
        if(raw)ok=ok&&frame_labels_[c]->text().contains(uiText("Group 1","组帧号 1"));
      }
      auto second=begin(2,raw?2000:0,raw);
      for(unsigned c:{0u,2u,3u})lane(second,2,raw?2000:0,c,raw);
      settle();
      ok=ok&&profile_preview_rendered_==std::array<uint64_t,4>{1,1,1,1};
      auto third=begin(3,raw?3000:0,raw);settle();
      ok=ok&&no_group_notice()&&
          profile_preview_rendered_==std::array<uint64_t,4>{2,1,2,2};
      lane(second,2,raw?2000:0,1,raw);settle(); // Late decode cannot mix into group3.
      ok=ok&&profile_preview_rendered_[1]==1;
      for(unsigned c:{2u,1u,3u,0u})lane(third,3,raw?3000:0,c,raw);
      settle();
      for(unsigned c=0;c<4;++c)
        ok=ok&&latest_camera_images_[c].pixel(0,0)==qRgb(3,c,30);
      // Complete group4 waits for Qt; group5 must not prevent its display or
      // create a cumulative UI/log warning. Mailbox diagnostics stay internal.
      auto fourth=begin(4,raw?4000:0,raw);
      for(unsigned c=0;c<4;++c)lane(fourth,4,raw?4000:0,c,raw);
      auto fifth=begin(5,raw?5000:0,raw);settle();
      ok=ok&&no_group_notice()&&latest_camera_frame_id_==4;
      lane(fifth,5,raw?5000:0,0,raw);
      if(grouped_preview_mailbox_.expire(camera_preview_generation_.load(),cameraMonotonicMs()+1001))
        postGroupedPreview(camera_preview_generation_.load());
      settle();
      ok=ok&&no_group_notice()&&latest_camera_images_[0].pixel(0,0)==qRgb(5,0,30);
      // A queued callback from the previous capture must not consume new data.
      auto old=begin(6,raw?6000:0,raw);
      for(unsigned c=0;c<4;++c)lane(old,6,raw?6000:0,c,raw);
      resetUi();auto fresh=begin(1,raw?7000:0,raw);
      for(unsigned c=0;c<4;++c)lane(fresh,1,raw?7000:0,c,raw);
      settle();
      ok=ok&&profile_preview_rendered_==std::array<uint64_t,4>{1,1,1,1}&&no_group_notice();
    }
    // Enlarged preview must see one fully committed group, not four
    // intermediate lane updates. Observe the real scene update synchronously.
    auto* zoom_view = dynamic_cast<prism_viewer::ui::ZoomableImageView*>(
        live_camera_zoom_dialog_->findChild<QGraphicsView*>(QStringLiteral("cameraZoomImage")));
    unsigned expected_zoom_group=0, observed_zoom_updates=0;
    bool atomic_zoom=true;
    const auto zoom_observer=connect(zoom_view->scene(),&QGraphicsScene::sceneRectChanged,
        this,[&](const QRectF&) {
          if(!expected_zoom_group)return;
          ++observed_zoom_updates;
          for(unsigned c=0;c<4;++c)
            atomic_zoom=atomic_zoom&&!latest_camera_images_[c].isNull()&&
                latest_camera_images_[c].pixel(0,0)==qRgb(expected_zoom_group,c,30);
        });
    for(bool raw:{false,true}) {
      resetUi();
      const auto generation=camera_preview_generation_.load();
      for(unsigned group=1;group<=12;++group) {
        const auto stamp=raw?group*1000:0;
        const auto token=begin(group,stamp,raw);
        for(unsigned c=0;c<2;++c)lane(token,group,stamp,c,raw,8+group);
        // Toggle while the new group is incomplete, or while its complete
        // delivery is queued; neither operation invalidates capture generation.
        if(group>1) {
          showLiveCameraZoom((group-1)%4);
          live_camera_zoom_dialog_->hide();
          if(group%2)showLiveCameraZoom((group-1)%4);
        }
        for(unsigned c=2;c<4;++c)lane(token,group,stamp,c,raw,8+group);
        if(group>1&&!(group%2))showLiveCameraZoom((group-1)%4);
        expected_zoom_group=group;
        settle();
        expected_zoom_group=0;
        ok=ok&&no_group_notice()&&camera_preview_generation_.load()==generation;
        for(unsigned c=0;c<4;++c)
          ok=ok&&profile_preview_rendered_[c]==group;
      }
      live_camera_zoom_dialog_->hide();
    }
    disconnect(zoom_observer);
    ok=ok&&atomic_zoom&&observed_zoom_updates>0;
    std::cout<<"grouped_zoom_atomic="<<atomic_zoom<<" observed="<<observed_zoom_updates<<'\n';
    resetUi();
    auto incomplete=begin(2,8000);lane(incomplete,2,8000,0);
    begin(3,9000);settle();
    if(!screenshot.isEmpty())ok=camera_page_->grab().save(screenshot)&&ok;
    resetUi();
    std::cout<<"grouped_preview_ui="<<(ok?"PASS":"FAIL")<<'\n';
    return ok;
  }

  bool runCameraTransferSelfTest(const QString& screenshot) {
    const bool was_chinese = prism_viewer::common::chineseUi();
    QWidget* previous_page = tabs_->currentWidget();
    tabs_->setCurrentWidget(camera_page_);
    const auto settle = [] {
      for (int i = 0; i < 4; ++i) {
        QApplication::processEvents();
        QApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
      }
    };
    using State = prism_viewer::transfer::CameraTransferState;
    bool ok = true;
    for (bool chinese : {false, true}) {
      prism_viewer::common::setChineseUi(chinese);
      prism_viewer::transfer::CameraFrameDiagnostic diagnostic;
      diagnostic.frame_id = 12345;
      diagnostic.metadata_received = true;
      diagnostic.cameras[0].state = State::Complete;
      diagnostic.cameras[1] = {State::Partial, 32768, 120000};
      diagnostic.cameras[3].state = State::Invalid;
      queueCameraTransferDiagnostic(diagnostic, true);
      settle();
      ok = ok && frame_labels_[0]->text().contains(uiText("image complete", "本路图像完整")) &&
          frame_labels_[1]->text().contains(QStringLiteral("32768/120000")) &&
          frame_labels_[2]->text().contains(uiText("no image chunks received", "未收到图像分片")) &&
          frame_labels_[3]->text().contains(uiText("invalid/discontinuous", "图像分片异常"));
      for (size_t i = 0; i < frame_labels_.size(); ++i) {
        const auto* label = frame_labels_[i];
        ok = ok && (i == 0 || label->styleSheet().contains(QStringLiteral("#b42318"))) &&
            label->height() >= label->heightForWidth(label->width()) &&
            std::abs(label->parentWidget()->width() - frame_labels_[i ^ 1u]->parentWidget()->width()) <= 1;
      }
      if (chinese && !screenshot.isEmpty()) ok = camera_page_->grab().save(screenshot) && ok;
      queueCameraTransferDiagnostic(std::nullopt, true);
      settle();
      ok = ok && frame_labels_[0]->text().contains(uiText("camera unknown", "无法确定具体相机"));
      prism::VideoMeta metadata;
      queueCameraFrameSetStatus(12346, 1, 30, {4,4,4,4}, metadata);
      settle();
      for (const auto* label : frame_labels_)
        ok = ok && label->styleSheet().isEmpty() && label->toolTip().isEmpty();
    }
    resetUi();
    const auto independent = [&](unsigned camera,uint64_t sequence,QRgb color,
                                 bool full_resolution = false, bool flush = true) {
      DecodedCameraPreviewJob decoded;
      decoded.independent_image=true;
      decoded.received_frame_sets=sequence;
      decoded.generation=camera_preview_generation_.load();
      decoded.images[camera]=QImage(8,8,QImage::Format_RGB32);
      decoded.images[camera].fill(color);
      decoded.full_resolution[camera]=full_resolution;
      publishDecodedCameraPreview(std::move(decoded));
      if (flush) settle();
    };
    independent(1,3,qRgb(1,2,3));
    independent(0,2,qRgb(4,5,6),true); // Slow lane must survive a newer other lane.
    independent(0,1,qRgb(7,8,9)); // Old image on the same lane must be rejected.
    independent(3,5,qRgb(10,11,12));
    independent(2,4,qRgb(13,14,15));
    ok=ok&&profile_preview_rendered_==std::array<uint64_t,4>{1,1,1,1}&&
        latest_camera_images_[0].pixel(0,0)==qRgb(4,5,6)&&
        latest_camera_images_[1].pixel(0,0)==qRgb(1,2,3)&&
        latest_camera_images_[2].pixel(0,0)==qRgb(13,14,15)&&
        latest_camera_images_[3].pixel(0,0)==qRgb(10,11,12)&&
        latest_camera_full_resolution_==std::array<bool,4>{true,false,false,false};
    showLiveCameraZoom(1);
    auto* zoom_view = dynamic_cast<prism_viewer::ui::ZoomableImageView*>(
        live_camera_zoom_dialog_->findChild<QGraphicsView*>(QStringLiteral("cameraZoomImage")));
    ok = ok && zoom_view && !zoom_view->hasImage();
    applyProfileGpuFault(2,QStringLiteral("GPU unavailable; no CPU fallback"));
    independent(2,6,qRgb(99,99,99)); // In-flight preview must not hide a GPU fault.
    independent(0,7,qRgb(20,21,22)); // A healthy lane remains live.
    ok=ok&&latest_camera_images_[2].isNull()&&profile_preview_rendered_[2]==1&&
        frame_labels_[2]->text().contains(QStringLiteral("GPU unavailable"))&&
        image_labels_[2]->text().contains(QStringLiteral("GPU unavailable"))&&
        latest_camera_images_[0].pixel(0,0)==qRgb(20,21,22);
    resetUi();
    ok = ok && latest_camera_full_resolution_ == std::array<bool,4>{} &&
        zoom_view && !zoom_view->hasImage();
    // All lanes finish before Qt processes any frame. The old shared one-frame
    // UI cap silently dropped three of these independent images.
    for (unsigned c=0;c<4;++c)
      independent(c,c+1,qRgb(c+1,20,30),false,false);
    settle();
    ok = ok && profile_preview_rendered_ == std::array<uint64_t,4>{1,1,1,1};
    for (unsigned c=0;c<4;++c)
      ok = ok && !latest_camera_images_[c].isNull() &&
           latest_camera_images_[c].pixel(0,0) == qRgb(c+1,20,30);
    resetUi();
    // Exercise the real asynchronous JPEG worker and both publication paths.
    // No device enumeration or capture is performed by this offline self-test.
    QImage source(1280,1024,QImage::Format_RGB32);
    source.fill(qRgb(60,100,160));
    QByteArray encoded;
    QBuffer buffer(&encoded);
    buffer.open(QIODevice::WriteOnly);
    ok = source.save(&buffer,"JPG",90) && ok;
    const auto decode = [&](bool independent_image, uint64_t sequence) {
      CameraPreviewJob job;
      job.independent_image = independent_image;
      job.received_frame_sets = sequence;
      job.generation = camera_preview_generation_.load();
      job.maximum_preview_size = QSize(640,512);
      for (size_t c=0;c<4;++c)
        if (!independent_image || c==1) job.jpeg[c].assign(encoded.begin(),encoded.end());
      // Insert a synthetic frame into the normal bounded decode queue.
      camera_preview_enabled_.store(true);
      enqueueCameraPreview(std::move(job));
      const auto until = std::chrono::steady_clock::now()+std::chrono::seconds(3);
      while (std::chrono::steady_clock::now()<until) {
        settle();
        if (latest_camera_images_[1].size()==source.size() && latest_camera_full_resolution_[1]) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      return false;
    };
    ok = decode(false,1) && ok;
    ok = ok && latest_camera_full_resolution_ == std::array<bool,4>{false,true,false,false} &&
        latest_camera_images_[0].size()==QSize(640,512) && zoom_view && zoom_view->hasImage();
    resetUi();
    // Independent decoding must not be blocked by an outstanding legacy
    // frame-set notification. The old pre-decode global gate dropped it.
    camera_preview_ui_posts_pending_.store(1);
    ok = decode(true,1) && ok;
    camera_preview_ui_posts_pending_.store(0);
    ok = ok && zoom_view && zoom_view->hasImage();
    applyProfileGpuFault(1,QStringLiteral("GPU unavailable"));
    ok = ok && !latest_camera_full_resolution_[1] && zoom_view && !zoom_view->hasImage();
    live_camera_zoom_dialog_->hide();
    resetUi();
    // Hiding camera preview invalidates in-flight decodes, but must also move
    // its independent mailbox to the new generation. Exercise the real tab
    // lifecycle, not just mailbox.reset() in isolation.
    for (int round=0;round<3;++round) {
      tabs_->setCurrentWidget(camera_page_);
      const auto old_generation=camera_preview_generation_.load();
      independent(0,100+round*10,qRgb(30,40,50),false,false);
      tabs_->setCurrentWidget(imu_page_);
      settle(); // An old UI notification must not drain a new generation.
      tabs_->setCurrentWidget(camera_page_);
      DecodedCameraPreviewJob stale;
      stale.independent_image=true;
      stale.received_frame_sets=9999;
      stale.generation=old_generation;
      stale.images[0]=QImage(8,8,QImage::Format_RGB32);
      stale.images[0].fill(qRgb(255,0,0));
      publishDecodedCameraPreview(std::move(stale));
      for (unsigned c=0;c<4;++c)
        independent(c,101+round*10+c,qRgb(70+round,c,90),false,false);
      settle();
      bool resumed=true;
      for (unsigned c=0;c<4;++c)
        resumed=resumed&&!latest_camera_images_[c].isNull()&&
            latest_camera_images_[c].pixel(0,0)==qRgb(70+round,c,90);
      if (!resumed) std::cerr << "independent camera resume after tab switch FAILED round=" << round << '\n';
      ok=resumed&&ok;
    }
    // Missing-camera UI must be driven by RX evidence, not a four-lane stall
    // or the lossy decode queue. Exercise all masks and recovery in both UIs.
    for (bool chinese : {false, true}) {
      prism_viewer::common::setChineseUi(chinese);
      for (unsigned mask = 0; mask < 16; ++mask) {
        resetUi();
        const auto now = cameraMonotonicMs();
        camera_lane_progress_.start(now);
        camera_lane_progress_.receive(static_cast<uint8_t>(mask), 1, now, true);
        prism::VideoMeta meta; meta.valid = true; meta.cameras = 4;
        std::array<size_t,4> sizes{};
        for (unsigned c=0;c<4;++c) if(mask&(1u<<c)) {sizes[c]=4; meta.exposure_us[c]=100;}
        queueCameraFrameSetStatus(1,1,30,sizes,meta);
        refreshCameraPresence(); settle();
        for(unsigned c=0;c<4;++c) independent(c,1,qRgb(10+c,20,30));
        for(unsigned c=0;c<4;++c) {
          const bool missing=!(mask&(1u<<c));
          ok=ok&&camera_missing_notice_[c]==missing&&latest_camera_images_[c].isNull()==missing&&
              camera_frames_[c]==(missing?0u:1u);
          if(missing) ok=ok&&frame_labels_[c]->text().contains(uiText("no image received","未收到图像"))&&
              frame_labels_[c]->styleSheet().contains(QStringLiteral("#b42318"));
        }
        if(chinese&&mask==13&&!screenshot.isEmpty()) ok=camera_page_->grab().save(screenshot)&&ok;
        const auto log_before=log_text_->toPlainText();
        refreshCameraPresence();
        ok=ok&&log_before==log_text_->toPlainText(); // No repeated warning flood.
        camera_lane_progress_.receive(15,2,now+1,true);
        refreshCameraPresence();
        // Decode queued before recovery cannot restore an absent lane.
        for(unsigned c=0;c<4;++c) independent(c,1,qRgb(255,0,0));
        for(unsigned c=0;c<4;++c) if(!(mask&(1u<<c))) ok=ok&&latest_camera_images_[c].isNull();
        for(unsigned c=0;c<4;++c) independent(c,2,qRgb(50+c,60,70));
        for(unsigned c=0;c<4;++c) ok=ok&&!camera_missing_notice_[c]&&
            !latest_camera_images_[c].isNull()&&frame_labels_[c]->styleSheet().isEmpty();
      }
      resetUi();
      const auto now=cameraMonotonicMs();
      camera_lane_progress_.start(now-6000);
      camera_lane_progress_.receive(15,1,now-6000);
      camera_lane_progress_.receive(13,2,now);
      refreshCameraPresence();
      ok=ok&&camera_missing_notice_==std::array<bool,4>{false,true,false,false};
      tabs_->setCurrentWidget(imu_page_); settle();
      tabs_->setCurrentWidget(camera_page_); settle();
      independent(1,1,qRgb(255,0,0));
      ok=ok&&latest_camera_images_[1].isNull()&&camera_missing_notice_[1];
      camera_lane_progress_.receive(2,3,cameraMonotonicMs());
      independent(1,3,qRgb(50,60,70));
      ok=ok&&!camera_missing_notice_[1]&&!latest_camera_images_[1].isNull();
    }
    resetUi();
    prism_viewer::common::setChineseUi(was_chinese);
    tabs_->setCurrentWidget(previous_page);
    return ok;
  }

  bool runCameraGainSelfTest(const QString& screenshot) {
    const bool was_chinese = prism_viewer::common::chineseUi();
    QWidget* previous_page = tabs_->currentWidget();
    tabs_->setCurrentWidget(camera_page_);
    const auto settle = [] {
      for (int i = 0; i < 4; ++i) {
        QApplication::processEvents();
        QApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
      }
    };
    const std::array<QString, 4> analog = {
        QStringLiteral("1×"), QStringLiteral("1.03125×"),
        QStringLiteral("16.5×"), QStringLiteral("124×")};
    bool ok = true;
    for (bool chinese : {false, true}) {
      prism_viewer::common::setChineseUi(chinese);
      prism::VideoMeta meta;
      meta.valid = true; meta.cameras = 4;
      meta.exposure_us.fill(50);
      meta.analog_gain_x1024.fill(1024);
      meta.digital_gain_x1024.fill(1024);
      queueCameraFrameSetStatus(1, 1, 10, {1024, 1024, 1024, 1024}, meta);
      settle();
      std::array<int, 4> widths{};
      for (size_t i = 0; i < widths.size(); ++i)
        widths[i] = frame_labels_[i]->parentWidget()->width();

      meta.exposure_us = {995000, 50, 12345, 50000};
      meta.analog_gain_x1024 = {1024, 1056, 16896, 126976};
      meta.digital_gain_x1024 = {2048, 4096, 1024, 0};
      queueCameraFrameSetStatus(4294967295u, 9876543210ull, 30,
                               {4194304, 1024, 4194304, 1024}, meta);
      updateMeta(meta);
      settle();
      for (size_t i = 0; i < frame_labels_.size(); ++i) {
        const auto* label = frame_labels_[i];
        const QString a = uiText("analog gain=", "模拟增益=") + analog[i];
        const QString d = uiText("digital gain", "数字增益");
        const bool values_ok = label->text().contains(a) && !label->text().contains(d) &&
            !label->toolTip().contains(d) &&
            !label->text().contains(QStringLiteral("complete sets")) &&
            !label->text().contains(QStringLiteral("完整帧组")) &&
            meta_text_->toPlainText().contains(a) &&
            !meta_text_->toPlainText().contains(d);
        const bool layout_ok = label->wordWrap() && label->width() > 0 &&
            label->parentWidget()->width() == widths[i] &&
            std::abs(widths[i] - widths[i ^ 1u]) <= 1 &&
            label->height() >= label->heightForWidth(label->width()) &&
            label->parentWidget()->rect().contains(label->geometry());
        ok = ok && values_ok && layout_ok;
        std::cout << "camera_gain_fixture language=" << (chinese ? "zh" : "en")
                  << " camera=" << i << " values=" << values_ok
                  << " layout=" << layout_ok << " width=" << widths[i]
                  << " height=" << label->height()
                  << " required_height=" << label->heightForWidth(label->width())
                  << " x=" << label->x() << " y=" << label->y()
                  << " label_width=" << label->width()
                  << " tile_height=" << label->parentWidget()->height()
                  << " now_width=" << label->parentWidget()->width() << '\n';
      }
      if (!screenshot.isEmpty() && chinese)
        ok = camera_page_->grab().save(screenshot) && ok;
      meta.valid = false;  // Never retain or invent gain for unavailable metadata.
      queueCameraFrameSetStatus(2, 2, 10, {4,4,4,4}, meta);
      updateMeta(meta);
      settle();
      for (const auto* label : frame_labels_) {
        ok = ok && label->text().contains(uiText("analog gain=—", "模拟增益=—")) &&
            !label->text().contains(uiText("digital gain", "数字增益"));
      }
    }
    prism_viewer::common::setChineseUi(was_chinese);
    tabs_->setCurrentWidget(previous_page);
    return ok;
  }

 protected:
  void closeEvent(QCloseEvent* event) override {
    if(directory_export_running_){directory_export_cancel_=true;event->ignore();return;}
    cors_session_.stop();
    stopWorker();
    dataset_recorder_.stop();
    client_.closeDevice();
    event->accept();
  }

  void changeEvent(QEvent* event) override {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) {
      updateVisualizationActivity();
    }
  }

 private:
  void updateVisualizationActivity() {
    if (tabs_ == nullptr || camera_page_ == nullptr ||
        imu_page_ == nullptr || lidar_page_ == nullptr) {
      return;
    }
    const bool window_active = !isMinimized();
    const bool camera_active =
        window_active &&
        (tabs_->currentWidget() == camera_page_ ||
         live_camera_zoom_visible_.load(std::memory_order_acquire));
    const bool was_camera_active =
        camera_preview_enabled_.exchange(camera_active,
                                         std::memory_order_acq_rel);
    if (was_camera_active && !camera_active) {
      const auto generation =
          camera_preview_generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
      independent_preview_mailbox_.reset(generation);
      resetGroupedPreview(generation);
      std::lock_guard<std::mutex> lock(camera_preview_mutex_);
      camera_preview_jobs_.clear();
      camera_preview_completed_.clear();
      camera_preview_next_sequence_ = 1;
    }
    {
      std::lock_guard<std::mutex> lock(imu_ui_mutex_);
      pending_imu_ui_dirty_.fill(false);
      for (auto& samples : pending_imu_plot_samples_) samples.clear();
    }
    const bool imu_active =
        window_active && tabs_->currentWidget() == imu_page_;
    imu_ui_enabled_.store(imu_active, std::memory_order_release);
    if (imu_plot_ != nullptr) imu_plot_->setActive(imu_active);
    if (dataset_imu_plot_ != nullptr) {
      dataset_imu_plot_->setActive(
          window_active && tabs_->currentWidget() == dataset_page_ &&
          dataset_sensor_tabs_ != nullptr &&
          dataset_sensor_tabs_->currentIndex() == 1);
    }
    lidar_ui_enabled_.store(
        window_active && tabs_->currentWidget() == lidar_page_,
        std::memory_order_release);
  }

  void setStatusAppearance(bool warning) {
    status_label_->setStyleSheet(
        warning
            ? QStringLiteral(
                  "background: #fffaeb; border: 1px solid #fedf89; border-radius: 6px;"
                  "padding: 8px 10px; color: #b54708; font-weight: 600;")
            : QStringLiteral(
                  "background: #ffffff; border: 1px solid #d9e2ef; border-radius: 6px;"
                  "padding: 8px 10px; color: #344054;"));
  }

  void showOpenDeviceHint(const QString& section) {
    setStatusAppearance(true);
    status_label_->setText(
        uiText("%1 unavailable: please open a device first",
               "%1 不可用：请先打开设备").arg(section));
  }

  template <typename Function>
  std::invoke_result_t<Function&> withClientIo(Function&& function) {
    std::lock_guard<std::mutex> lock(client_io_mutex_);
    return function();
  }

  template <typename Function>
  std::invoke_result_t<Function&> runCorsUsbCommand(Function&& function) {
    std::lock_guard<std::mutex> lock(client_io_mutex_);
    const auto started_at = std::chrono::steady_clock::now();
    const auto record_duration = [this, started_at]() {
      const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now() - started_at);
      cors_usb_command_time_us_.fetch_add(
          static_cast<uint64_t>(std::max<int64_t>(0, elapsed.count())),
          std::memory_order_acq_rel);
    };
    try {
      if constexpr (std::is_void_v<std::invoke_result_t<Function&>>) {
        function();
        record_duration();
        return;
      } else {
        auto result = function();
        record_duration();
        return result;
      }
    } catch (...) {
      record_duration();
      throw;
    }
  }

  void rememberRtkCorrectionStatus(
      const prism_viewer::communication::RtkCorrectionStatus& status) {
    std::lock_guard<std::mutex> lock(rtk_telemetry_mutex_);
    latest_rtk_correction_status_ = status;
  }



  void pollIdleRtkTelemetry() {
    if (!client_.isOpen() || maintenance_only_ || worker_running_ || time_sync_running_ ||
        wifi_operation_running_ || camera_exposure_operation_running_ ||
        camera_encoding_operation_running_ || lidar_network_operation_running_ ||
        upgrade_running_) {
      return;
    }
    std::unique_lock<std::mutex> lock(client_io_mutex_, std::try_to_lock);
    if (!lock.owns_lock()) return;
    for (size_t index = 0; index < 32u; ++index) {
      try {
        const prism::Frame frame = client_.readFrame(1u);
        if (frame.type == prism::FrameType::Heartbeat) {
          updateHeartbeat(prism_runtime::parseHeartbeat(frame));
        }
      } catch (const std::exception&) {
        break;
      }
    }
    const auto now = std::chrono::steady_clock::now();
    queryGnssObservations(); // client_io_mutex_ already held
    if (now >= next_idle_gnss_timing_query_) {
      next_idle_gnss_timing_query_ = now + std::chrono::milliseconds(100);
      try {
        updateGnssTimingStatus(client_.gnssTimingStatus());
      } catch (const std::exception& error) {
        appendLog(QStringLiteral("Idle GNSS timing refresh failed: %1")
                      .arg(QString::fromUtf8(error.what())));
      }
      queryGnssReceptionStatus();  // client_io_mutex_ is already held.
    }
  }

  void queryInitialGnssObservations() {
    gnss_observation_cursor_=gnss_observation_session_=0;
    next_gnss_observation_query_={};
    gnss_visualization_->reset();
    withClientIo([this](){queryGnssObservations();});
  }

  void startCorsSession(
      const prism_viewer::cors::CorsConfiguration& configuration) {
    if (!client_.isOpen()) {
      showOpenDeviceHint(QStringLiteral("CORS / RTK"));
      return;
    }
    if (time_sync_running_ || wifi_operation_running_ ||
        camera_exposure_operation_running_ ||
        camera_encoding_operation_running_ ||
        lidar_network_operation_running_ || upgrade_running_) {
      QMessageBox::warning(
          this, uiText("CORS controls unavailable", "CORS 控制不可用"),
          uiText("Wait for the current device operation to finish.",
                 "请等待当前设备操作完成。"));
      return;
    }

    prism_viewer::cors::NativeCorsTransport transport;
    transport.port = [this]() { return runCorsUsbCommand([this]() { return client_.timeSyncPortStatus(); }); };
    transport.save = [this](const prism::TimeSyncCorsConfiguration& config) {
      return runCorsUsbCommand([this, &config]() { return client_.saveTimeSyncCorsConfiguration(config); });
    };
    transport.start = [this](const prism::RtkStartOptions& options) {
      return runCorsUsbCommand([this, &options]() { return client_.startRtk(options); });
    };
    transport.status = [this]() { return runCorsUsbCommand([this]() { return client_.timeSyncRtkStatus(); }); };
    transport.stop = [this]() { return runCorsUsbCommand([this]() { return client_.stopRtk(5000); }); };

    try {
      cors_session_.startNative(
          configuration, std::move(transport),
          [this, provider = configuration.service_provider,
           mountpoint = configuration.mountpoint](
              const prism_viewer::cors::CorsSessionStatus& status) {
            post([this, provider, mountpoint, status]() {
              const bool phase_changed =
                  status.phase != latest_cors_status_.phase;
              latest_cors_status_ = status;
              if (cors_panel_ != nullptr) cors_panel_->setSessionStatus(status);
              if (phase_changed) {
                appendLogLine(
                    QDateTime::currentDateTime().toString(
                        QStringLiteral("HH:mm:ss.zzz ")) +
                    QStringLiteral(
                        "CORS phase=%1 serviceProvider=%2 mountpoint=%3 "
                        "endpoint=%4 error=%5")
                        .arg(prism_viewer::cors::corsSessionPhaseName(
                                 status.phase),
                             provider, mountpoint, status.endpoint,
                             status.error));
              }
              refreshControls();
            });
          });
      appendLog(
          QStringLiteral("CORS requested serviceProvider=%1 mountpoint=%2")
              .arg(configuration.service_provider, configuration.mountpoint));
    } catch (const std::exception& error) {
      prism_viewer::cors::CorsSessionStatus status;
      status.phase = prism_viewer::cors::CorsSessionPhase::Error;
      status.error = QString::fromUtf8(error.what());
      latest_cors_status_ = status;
      cors_panel_->setSessionStatus(status);
    }
    refreshControls();
  }

  void stopCorsSession() {
    if (cors_session_.active()) {
      auto stopping = latest_cors_status_;
      stopping.phase = prism_viewer::cors::CorsSessionPhase::Stopping;
      cors_panel_->setSessionStatus(stopping);
    }
    cors_session_.stop();
    appendLog(QStringLiteral("CORS stop requested; device confirmation pending"));
    refreshControls();
  }

  void startTimeSyncModeOperation(std::optional<prism::TimeSyncPortMode> mode) {
    if (!client_.isOpen() || worker_running_ || time_sync_running_ ||
        wifi_operation_running_ || camera_exposure_operation_running_ ||
        camera_encoding_operation_running_ || lidar_network_operation_running_ ||
        upgrade_running_ || cors_session_.active() || client_.streamTransferActive()) {
      cors_panel_->setTimeSyncError(uiText("Stop capture/CORS and wait for other operations.",
          "请停止采集和 CORS，并等待其他操作完成。"));
      return;
    }
    if (mode) {
      QString wiring = *mode == prism::TimeSyncPortMode::Rtk ? uiText(
          "Connect E18 to STM32 PA2 with common ground and an external 3.3V pull-up. Do not share with GNSS TX. STM32 USB must not be actively connected. RTK/CORS will NOT be started.",
          "E18 接 STM32 PA2，共地并加外部 3.3V 上拉；不可并接 GNSS TX。STM32 自身 USB 不可处于已连接通信状态。不会启动 RTK/CORS。") :
          *mode == prism::TimeSyncPortMode::PpsNmeaOutput ? uiText(
          "Output drives E18/E19. Disconnect external GNSS TX/PPS and all other drivers first to avoid electrical contention.",
          "输出将驱动 E18/E19。请先断开外部 GNSS TX、PPS 和其他输出源，避免电气冲突。") : uiText(
          "PPS to E19, NMEA TX to E18. Input baud must match the sender; this operation does not change baud.",
          "PPS 接 E19，NMEA TX 接 E18。输入波特率需与发送端一致；本操作不修改波特率。");
      if (QMessageBox::question(this, uiText("Confirm Timesync wiring", "确认 Timesync 接线"),
          wiring + uiText("\nSave this mode on RK?", "\n确认将此模式保存在 RK 本地？"),
          QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    }
    operation_controller_.join();
    camera_encoding_operation_running_ = true;
    refreshControls();
    operation_controller_.start([this, mode] {
      try {
        const auto status = withClientIo([this, mode] {
          if(mode) {
            const auto info=client_.deviceInfo();
            const auto lidar=client_.lidarStatus();
            if(info.camera_streaming_mask || info.imu_receiving_mask || lidar.enabled)
              throw std::runtime_error("Stop capture on the device before switching Timesync mode");
            client_.setTimeSyncPortMode(*mode);
          }
          return client_.timeSyncPortStatus();
        });
        std::optional<prism::TimeSyncRtkStatus> module;
        QString module_error;
        try { module=withClientIo([this] { return client_.timeSyncRtkStatus(); }); }
        catch(const std::exception& e) { module_error=toQString(e.what()); }
        std::optional<prism::TimeSyncRtkVersions> module_versions;
        try { module_versions=withClientIo([this] { return client_.timeSyncRtkVersions(); }); }
        catch(const std::exception&) {} // Optional metadata must not hide mode/status.
        post([this,status,module,module_error,module_versions] {
          camera_encoding_operation_running_=false;
          cors_panel_->setTimeSyncStatus(status,module,module_error);
          cors_panel_->setRtkModuleVersions(module_versions);
          device_info_panel_->setRtkModuleVersions(module_versions);
          refreshControls();
        });
      } catch(const std::exception& e) {
        const QString error=toQString(e.what());
        post([this,error] {
          camera_encoding_operation_running_=false;
          cors_panel_->setTimeSyncError(error + uiText("; refresh before retrying.", "；重试前请刷新确认实际状态。"));
          refreshControls();
        });
      }
    });
  }

  void startCameraEncodingOperation(
      std::optional<prism::DeviceConfiguration> requested,
      bool gnss_operation) {
    if (!client_.isOpen()) {
      showOpenDeviceHint(gnss_operation
                             ? uiText("GNSS input", "GNSS 输入")
                             : uiText("Camera stream", "相机流"));
      return;
    }
    if (camera_encoding_operation_running_) return;
    if (time_sync_running_ || wifi_operation_running_ ||
        camera_exposure_operation_running_ || cors_session_.active() ||
        upgrade_running_ ||
        (!gnss_operation &&
         (worker_running_ || client_.streamTransferActive()))) {
      QMessageBox::warning(
          this,
          uiText("Device settings unavailable", "设备设置不可用"),
          uiText("Stop capture before changing frame rate or JPEG quality, "
                 "or wait for the current device operation to finish. GNSS "
                 "UART baud alone can be changed during capture.",
                 "修改相机帧率或 JPEG 质量前请停止采集，或等待当前设备操作"
                 "完成。仅修改 GNSS UART 波特率时可在采集中生效。"));
      return;
    }

    operation_controller_.join();
    camera_encoding_operation_running_ = true;
    if (gnss_operation) {
      cors_panel_->setConfigurationBusy(
          true,
          requested.has_value()
              ? uiText("Saving GNSS input baud...",
                       "正在保存 GNSS 输入波特率……")
              : uiText("Reading GNSS input baud...",
                       "正在读取 GNSS 输入波特率……"));
    } else {
      camera_encoding_panel_->setBusy(
          true,
          requested.has_value()
              ? uiText("Saving persistent camera settings...",
                       "正在保存持久化相机设置……")
              : uiText("Reading persistent camera settings...",
                       "正在读取持久化相机设置……"));
    }
    refreshControls();

    operation_controller_.start([this, requested, gnss_operation]() {
      try {
        prism::DeviceConfiguration configuration = withClientIo(
            [this]() { return client_.deviceConfiguration(); });
        if (requested.has_value()) {
          uint32_t field_mask = 0u;
          if (gnss_operation) {
            if (configuration.gnss_uart_baud != requested->gnss_uart_baud)
              field_mask |= prism::kDeviceConfigFieldGnssUartBaud;
            configuration.gnss_uart_baud = requested->gnss_uart_baud;
          } else {
            if (configuration.camera_fps != requested->camera_fps)
              field_mask |= prism::kDeviceConfigFieldCameraFps;
            if (configuration.mjpeg_quality != requested->mjpeg_quality)
              field_mask |= prism::kDeviceConfigFieldMjpegQuality;
            configuration.camera_fps = requested->camera_fps;
            configuration.mjpeg_quality = requested->mjpeg_quality;
          }
          if (field_mask != 0u) {
            configuration = withClientIo([this, configuration, field_mask]() {
              return client_.saveDeviceConfiguration(
                  configuration, field_mask);
            });
          }
        }
        post([this, configuration, requested, gnss_operation]() {
          camera_encoding_operation_running_ = false;
          camera_encoding_panel_->setConfiguration(configuration);
          cors_panel_->setDeviceConfiguration(configuration);
          camera_exposure_panel_->setCameraFps(configuration.camera_fps);
          camera_encoding_panel_->setBusy(false);
          cors_panel_->setConfigurationBusy(false);
          if (latest_device_info_valid_) {
            latest_device_info_.camera_fps =
                static_cast<uint16_t>(configuration.camera_fps);
            device_info_panel_->setInfo(
                latest_device_info_, latest_time_sync_provider_);
            renderDeviceInfoStatus();
          }
          setStatusAppearance(false);
          if (gnss_operation) {
            status_label_->setText(
                requested.has_value()
                    ? uiText("GNSS input baud saved: %1",
                             "GNSS 输入波特率已保存：%1")
                          .arg(configuration.gnss_uart_baud)
                    : uiText("GNSS input baud refreshed: %1",
                             "GNSS 输入波特率已刷新：%1")
                          .arg(configuration.gnss_uart_baud));
          } else {
            status_label_->setText(
                requested.has_value()
                    ? uiText("Camera settings saved: %1 FPS · JPEG %2",
                             "相机设置已保存：%1 FPS · JPEG %2")
                          .arg(configuration.camera_fps)
                          .arg(configuration.mjpeg_quality)
                    : uiText("Camera settings refreshed: %1 FPS · JPEG %2",
                             "相机设置已刷新：%1 FPS · JPEG %2")
                          .arg(configuration.camera_fps)
                          .arg(configuration.mjpeg_quality));
          }
          appendLogLine(
              QDateTime::currentDateTime().toString(
                  QStringLiteral("HH:mm:ss.zzz ")) +
              QStringLiteral(
                  "Device settings %1 fps=%2 jpeg_quality=%3 "
                  "gnss_uart_baud=%4 generation=%5")
                  .arg(requested.has_value() ? QStringLiteral("saved")
                                             : QStringLiteral("refreshed"))
                  .arg(configuration.camera_fps)
                  .arg(configuration.mjpeg_quality)
                  .arg(configuration.gnss_uart_baud)
                  .arg(configuration.generation));
          refreshControls();
        });
      } catch (const std::exception& ex) {
        const QString error = toQString(ex.what());
        post([this, error, gnss_operation]() {
          camera_encoding_operation_running_ = false;
          camera_encoding_panel_->setBusy(false);
          cors_panel_->setConfigurationBusy(false);
          if (gnss_operation) {
            cors_panel_->setConfigurationError(error);
          } else {
            camera_encoding_panel_->setError(error);
          }
          setStatusAppearance(true);
          status_label_->setText(
              (gnss_operation
                   ? uiText("GNSS input configuration failed: %1",
                            "GNSS 输入配置失败：%1")
                   : uiText("Camera stream configuration failed: %1",
                            "相机流配置失败：%1"))
                  .arg(error));
          appendLogLine(
              QDateTime::currentDateTime().toString(
                  QStringLiteral("HH:mm:ss.zzz ")) +
              QStringLiteral("Camera stream configuration failed: %1")
                  .arg(error));
          refreshControls();
        });
      }
    });
  }

  struct CameraExposureOperationRequest {
    bool apply = false;
    prism::ExposureConfiguration configuration;
    prism::ExposureLimits limits;
    std::optional<prism_viewer::NativeControlRequest> native;
    int mixed_group=-1;
    std::optional<prism::ExposureGroupConfiguration> mixed_value;
  };

  void startMixedExposureOperation(uint8_t group,std::optional<prism::ExposureGroupConfiguration> value) {
    if(!client_.isOpen()||capture_model_.load()!=prism::DeviceModel::Prism21312V0||group>1||
       camera_exposure_operation_running_||time_sync_running_||wifi_operation_running_||camera_encoding_operation_running_||upgrade_running_)return;
    CameraExposureOperationRequest request;request.mixed_group=group;request.mixed_value=value;request.apply=value.has_value();
    camera_exposure_operation_running_=true;mixed_exposure_panel_->setBusy(true);refreshControls();
    if(worker_running_){std::lock_guard<std::mutex> lock(camera_exposure_request_mutex_);pending_camera_exposure_request_=request;}
    else{operation_controller_.join();operation_controller_.start([this,request]{runCameraExposureOperation(request);});}
  }

  void publishNativeIdle(const prism::CameraControlIdleStatus& status) {
    post([this,status]() {
      camera_exposure_operation_running_=false;
      native_camera_control_panel_->setBusy(false);
      if(client_.isOpen() && capture_model_.load()==prism::DeviceModel::Prism415RSV0 && !worker_running_) {
        native_camera_control_panel_->setAvailability(true,false,false);
        native_camera_control_panel_->setIdle(status);
      }
      refreshControls();
    });
  }

  void publishNativeLive(const prism::CameraControlStatus& status) {
    post([this,status]() {
      camera_exposure_operation_running_=false;
      native_camera_control_panel_->setBusy(false);
      if(client_.isOpen() && capture_model_.load()==prism::DeviceModel::Prism415RSV0 && worker_running_) {
        native_camera_control_panel_->setAvailability(true,true,false);
        native_camera_control_panel_->setLive(status);
      }
      refreshControls();
    });
  }

  void startNativeCameraControlOperation(const prism_viewer::NativeControlRequest& native) {
    if(!client_.isOpen() || !native_control_available_ || capture_model_.load()!=prism::DeviceModel::Prism415RSV0 ||
       camera_exposure_operation_running_ || time_sync_running_ || wifi_operation_running_ ||
       camera_encoding_operation_running_ || upgrade_running_) return;
    CameraExposureOperationRequest request;request.native=native;request.apply=native.apply;
    camera_exposure_operation_running_=true;native_camera_control_panel_->setBusy(true);refreshControls();
    if(worker_running_) {
      std::lock_guard<std::mutex> lock(camera_exposure_request_mutex_);
      pending_camera_exposure_request_=request;
    } else {
      operation_controller_.join();
      operation_controller_.start([this,request](){runCameraExposureOperation(request);});
    }
  }

  void publishCameraExposureResult(
      const prism::ExposureConfiguration& configuration,
      const prism::ExposureLimits& limits, bool applied) {
    post([this, configuration, limits, applied]() {
      camera_exposure_operation_running_ = false;
      camera_exposure_panel_->setConfiguration(configuration, limits);
      camera_exposure_panel_->setBusy(false);
      setStatusAppearance(false);
      status_label_->setText(
          applied
              ? uiText("Runtime camera exposure applied",
                       "已应用相机运行时曝光设置")
              : uiText("Runtime camera exposure refreshed",
                       "已刷新相机运行时曝光设置"));
      appendLogLine(
          QDateTime::currentDateTime().toString(
              QStringLiteral("HH:mm:ss.zzz ")) +
          QStringLiteral(
              "Camera exposure %1 target=%2 automatic-mask=0x%3 "
              "limits-us=[%4,%5 effective=%6] gain-limits-x1024=[%7,%8] "
              "manual-us=[%9,%10,%11,%12] "
              "gain-x1024=[%13,%14,%15,%16]")
              .arg(applied ? QStringLiteral("applied")
                           : QStringLiteral("refreshed"))
              .arg(configuration.target_brightness)
              .arg(configuration.automatic_camera_mask, 2, 16,
                   QLatin1Char('0'))
              .arg(limits.min_exposure_time_us)
              .arg(limits.max_exposure_time_us)
              .arg(limits.effective_max_exposure_time_us)
              .arg(limits.min_gain_x1024)
              .arg(limits.max_gain_x1024)
              .arg(configuration.manual_exposure_time_us[0])
              .arg(configuration.manual_exposure_time_us[1])
              .arg(configuration.manual_exposure_time_us[2])
              .arg(configuration.manual_exposure_time_us[3])
              .arg(configuration.gain_x1024[0])
              .arg(configuration.gain_x1024[1])
              .arg(configuration.gain_x1024[2])
              .arg(configuration.gain_x1024[3]));
      refreshControls();
    });
  }

  void publishCameraExposureError(const QString& error) {
    post([this, error]() {
      camera_exposure_operation_running_ = false;
      camera_exposure_panel_->setBusy(false);
      camera_exposure_panel_->setError(error);
      native_camera_control_panel_->setBusy(false);
      native_camera_control_panel_->setError(error);
      setStatusAppearance(true);
      status_label_->setText(
          uiText("Camera exposure operation failed: %1",
                 "相机曝光操作失败：%1")
              .arg(error));
      appendLogLine(
          QDateTime::currentDateTime().toString(
              QStringLiteral("HH:mm:ss.zzz ")) +
          QStringLiteral("Camera exposure operation failed: %1").arg(error));
      refreshControls();
    });
  }

  void runCameraExposureOperation(
      const CameraExposureOperationRequest& request) {
    try {
      if(request.mixed_group>=0){
        if(capture_model_.load()!=prism::DeviceModel::Prism21312V0)throw std::runtime_error("Device changed; refresh group controls");
        const auto result=withClientIo([&]{return request.mixed_value?client_.setCameraExposureGroup(*request.mixed_value):client_.cameraExposureGroup(uint8_t(request.mixed_group));});
        post([this,result]{camera_exposure_operation_running_=false;mixed_exposure_panel_->setConfiguration(result,worker_running_);refreshControls();});
        return;
      }
      if(request.native) {
        const auto& r=*request.native;
        if(capture_model_.load()!=prism::DeviceModel::Prism415RSV0 || worker_running_)
          throw std::runtime_error("Capture state changed; refresh row/gain controls");
        const auto staged=withClientIo([&]() {
          if(!r.apply)return client_.cameraControlIdle();
          if(!r.idle || r.live)throw std::runtime_error("Idle state changed; refresh before staging");
          return client_.stageCameraControlIdle(*r.idle,r.configuration);
        });
        publishNativeIdle(staged);return;
      }
      if(capture_model_.load()==prism::DeviceModel::Prism415RSV0)
        throw std::runtime_error("415RSV0 requires the native row/gain interface; legacy exposure disabled");
      prism::ExposureLimits limits;
      prism::ExposureConfiguration configuration;
      withClientIo([&]() {
        if (request.apply) {
          limits = client_.setCameraExposureLimits(request.limits);
          configuration =
              client_.setExposureConfiguration(request.configuration);
        } else {
          limits = client_.cameraExposureLimits();
          configuration = client_.cameraExposure();
        }
      });
      publishCameraExposureResult(configuration, limits, request.apply);
    } catch (const std::exception& ex) {
      if(request.mixed_group>=0){const QString error=toQString(ex.what());const auto group=request.mixed_group;
        post([this,error,group]{camera_exposure_operation_running_=false;mixed_exposure_panel_->setError(group,error);refreshControls();});return;}
      publishCameraExposureError(toQString(ex.what()));
    }
  }

  bool processPendingCameraExposureOperation(bool capture_active = false) {
    std::optional<CameraExposureOperationRequest> request;
    {
      std::lock_guard<std::mutex> lock(camera_exposure_request_mutex_);
      if (!pending_camera_exposure_request_.has_value()) return false;
      request = std::move(pending_camera_exposure_request_);
      pending_camera_exposure_request_.reset();
    }
    if (capture_active && capture_model_.load() == prism::DeviceModel::Prism415RSV0) {
      try {
        if(!request->native)throw std::runtime_error("415RSV0 requires the native row/gain interface");
        withClientIo([&]() { native_camera_control_.begin(client_,*request->native); });
      } catch (const std::exception& ex) {
        publishCameraExposureError(toQString(ex.what()));
      }
      return false; // no synchronous command interval to compensate
    }
    runCameraExposureOperation(*request);
    return true;
  }

  void cancelPendingCameraExposureOperation(const QString& reason) {
    bool cancelled = false;
    {
      std::lock_guard<std::mutex> lock(camera_exposure_request_mutex_);
      cancelled = pending_camera_exposure_request_.has_value();
      pending_camera_exposure_request_.reset();
    }
    cancelled = cancelled || native_camera_control_.waiting();
    native_camera_control_.reset();
    if (cancelled) publishCameraExposureError(reason);
    if(cancelled)mixed_exposure_panel_->setBusy(false);
  }

  void startCameraExposureOperation(
      std::optional<prism::ExposureConfiguration> requested,
      std::optional<prism::ExposureLimits> requested_limits) {
    if (!client_.isOpen()) {
      showOpenDeviceHint(uiText("Camera exposure", "相机曝光"));
      return;
    }
    if (camera_exposure_operation_running_) return;
    if (time_sync_running_ || wifi_operation_running_ ||
        camera_encoding_operation_running_ || upgrade_running_) {
      QMessageBox::warning(
          this,
          uiText("Camera exposure controls unavailable",
                 "相机曝光控制不可用"),
          uiText("Wait for the current device operation to finish. Exposure "
                 "can be changed while normal capture is running.",
                 "请等待当前设备操作完成。正常采集中允许实时修改曝光。"));
      return;
    }

    CameraExposureOperationRequest request;
    request.apply = requested.has_value() && requested_limits.has_value();
    if (requested.has_value() != requested_limits.has_value()) {
      publishCameraExposureError(
          uiText("Incomplete camera exposure request",
                 "相机曝光请求不完整"));
      return;
    }
    if (request.apply) {
      request.configuration = *requested;
      request.limits = *requested_limits;
    }

    camera_exposure_operation_running_ = true;
    camera_exposure_panel_->setBusy(
        true,
        request.apply
            ? uiText("Applying runtime camera exposure...",
                     "正在应用相机运行时曝光设置……")
            : uiText("Reading runtime camera exposure...",
                     "正在读取相机运行时曝光设置……"));
    refreshControls();

    if (worker_running_) {
      {
        std::lock_guard<std::mutex> lock(camera_exposure_request_mutex_);
        pending_camera_exposure_request_ = request;
      }
      appendLog(QStringLiteral(
          "Camera exposure %1 queued on the active capture worker")
                    .arg(request.apply ? QStringLiteral("apply")
                                       : QStringLiteral("refresh")));
      return;
    }

    operation_controller_.join();
    operation_controller_.start(
        [this, request]() { runCameraExposureOperation(request); });
  }

  void startWifiHotspotOperation(
      std::optional<bool> requested_enabled) {
    if (!client_.isOpen()) {
      showOpenDeviceHint(uiText("Network", "网络"));
      return;
    }
    if (worker_running_ || time_sync_running_ ||
        wifi_operation_running_ || camera_exposure_operation_running_ ||
        camera_encoding_operation_running_ || cors_session_.active() ||
        upgrade_running_ ||
        client_.streamTransferActive()) {
      QMessageBox::warning(
          this,
          uiText("Wi-Fi hotspot controls unavailable",
                 "Wi-Fi 热点控制不可用"),
          uiText("Stop camera and IMU transfer and wait for the current "
                 "device operation to finish before changing Wi-Fi hotspot "
                 "settings.",
                 "请先停止相机和 IMU 传输，并等待当前设备操作完成后再更改 "
                 "Wi-Fi 热点设置。"));
      return;
    }
    operation_controller_.join();

    const QString operation =
        !requested_enabled.has_value()
            ? uiText("Reading Wi-Fi hotspot status...",
                     "正在读取 Wi-Fi 热点状态…")
            : (*requested_enabled
                   ? uiText("Enabling Wi-Fi hotspot...",
                            "正在开启 Wi-Fi 热点…")
                   : uiText("Disabling Wi-Fi hotspot...",
                            "正在关闭 Wi-Fi 热点…"));
    wifi_operation_running_ = true;
    wifi_hotspot_panel_->setBusy(true, operation);
    refreshControls();
    appendLog(!requested_enabled.has_value()
                  ? QStringLiteral("Reading Wi-Fi hotspot status")
                  : QStringLiteral("Setting Wi-Fi hotspot enabled=%1")
                        .arg(*requested_enabled ? 1 : 0));

    operation_controller_.start(
        [this, requested_enabled]() {
          try {
            const prism::WifiHotspotStatus status =
                requested_enabled.has_value()
                    ? client_.setWifiHotspotEnabled(*requested_enabled)
                    : client_.wifiHotspotStatus();
            post([this, status, requested_enabled]() {
              wifi_operation_running_ = false;
              wifi_hotspot_panel_->setStatus(
                  toWifiHotspotViewState(status));
              wifi_hotspot_panel_->setBusy(false);
              appendLogLine(
                  QDateTime::currentDateTime().toString(
                      QStringLiteral("HH:mm:ss.zzz ")) +
                  QStringLiteral(
                      "Wi-Fi hotspot status present=%1 enabled=%2 "
                      "ap=%3 dhcp=%4 persisted=%5 interface=%6 "
                      "ssid=%7 error=%8")
                      .arg(status.present ? 1 : 0)
                      .arg(status.enabled ? 1 : 0)
                      .arg(status.ap_running ? 1 : 0)
                      .arg(status.dhcp_running ? 1 : 0)
                      .arg(status.persisted ? 1 : 0)
                      .arg(toQString(status.interface_name))
                      .arg(toQString(status.ssid))
                      .arg(status.error_code));
              if (requested_enabled.has_value()) {
                setStatusAppearance(
                    status.error_code != 0 || !status.error.empty());
                status_label_->setText(
                    status.error_code == 0 && status.error.empty()
                        ? (*requested_enabled
                               ? uiText("Wi-Fi hotspot enabled",
                                        "Wi-Fi 热点已开启")
                               : uiText("Wi-Fi hotspot disabled",
                                        "Wi-Fi 热点已关闭"))
                        : uiText("Wi-Fi hotspot operation reported an error",
                                 "Wi-Fi 热点操作报告错误"));
              }
              refreshControls();
            });
          } catch (const std::exception& ex) {
            const QString error = toQString(ex.what());
            post([this, error]() {
              wifi_operation_running_ = false;
              wifi_hotspot_panel_->setError(error);
              wifi_hotspot_panel_->setBusy(false);
              appendLogLine(
                  QDateTime::currentDateTime().toString(
                      QStringLiteral("HH:mm:ss.zzz ")) +
                  QStringLiteral("Wi-Fi hotspot operation failed: %1")
                      .arg(error));
              refreshControls();
            });
          }
        });
  }

  void refreshDeviceList() {
    if (worker_running_ || wifi_operation_running_ || client_.isOpen()) {
      return;
    }

    const QString previous_serial = device_selector_->currentData().toString();
    device_selector_->clear();
    try {
      device_session_.refresh();
      int restore_index = -1;
      for (size_t i = 0; i < devices_.size(); ++i) {
        const QString serial = wideToQString(devices_[i].serial_number);
        const QString label = serial.isEmpty()
            ? uiText("Device %1 (no serial)", "设备 %1（无序列号）").arg(i + 1)
            : serial;
        device_selector_->addItem(label, serial);
        if (!previous_serial.isEmpty() && serial == previous_serial) {
          restore_index = static_cast<int>(i);
        }
      }
      if (restore_index >= 0) device_selector_->setCurrentIndex(restore_index);
      status_label_->setText(
          devices_.empty()
              ? uiText("No Prism USB device found", "未找到 Prism USB 设备")
              : uiText("Found %1 device(s); select a serial number",
                       "找到 %1 个设备，请选择序列号")
                    .arg(devices_.size()));
      setStatusAppearance(devices_.empty());
      appendLog(QStringLiteral("USB device scan found %1 device(s)")
                    .arg(devices_.size()));
    } catch (const std::exception& ex) {
      setStatusAppearance(true);
      status_label_->setText(
          uiText("Device scan failed: %1", "设备扫描失败：%1").arg(ex.what()));
      appendLog(QStringLiteral("Device scan failed: %1").arg(ex.what()));
    }
    refreshControls();

    if (automatic_device_open_pending_) {
      if (devices_.empty()) {
        host_time_sync_label_->setText(
            uiText("Automatic open: waiting for a Prism device",
                   "自动打开：正在等待 Prism 设备"));
        host_time_sync_label_->setStyleSheet(QStringLiteral(
            "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
            "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
      } else if (devices_.size() == 1u &&
                 !automatic_device_open_scheduled_) {
        automatic_device_open_scheduled_ = true;
        host_time_sync_label_->setText(
            uiText("Automatic open: opening the detected Prism device...",
                   "自动打开：正在打开检测到的 Prism 设备……"));
        host_time_sync_label_->setStyleSheet(QStringLiteral(
            "background: #eff8ff; color: #175cd3; border: 1px solid #b2ddff;"
            "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
        QTimer::singleShot(0, this, [this]() {
          automatic_device_open_scheduled_ = false;
          if (!automatic_device_open_pending_ || client_.isOpen() ||
              worker_running_ || devices_.size() != 1u) {
            return;
          }
          device_selector_->setCurrentIndex(0);
          appendLog(QStringLiteral(
              "Startup automatic open selected the only detected device"));
          openDevice();
        });
      } else if (devices_.size() > 1u) {
        host_time_sync_label_->setText(
            uiText("Automatic open: select and open one device",
                   "自动打开：请选择并打开一个设备"));
        host_time_sync_label_->setStyleSheet(QStringLiteral(
            "background: #fffaeb; color: #b54708; border: 1px solid #fedf89;"
            "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
      }
    }
  }

  void openNetworkDialog() {
    if (worker_running_ || wifi_operation_running_ || client_.isOpen()) return;
    automatic_device_open_pending_=false; // Never race automatic USB selection.
    QSettings settings(QStringLiteral("DIBULI"),QStringLiteral("PrismViewer"));
    QDialog dialog(this);
    dialog.setWindowTitle(uiText("Wi-Fi / Ethernet connection", "Wi-Fi / 有线网口连接"));
    auto* form=new QFormLayout(&dialog);
    auto* host=new QLineEdit(settings.value("network/host", "10.42.200.1").toString(),&dialog);
    host->setObjectName("networkHost");
    auto* port=new QSpinBox(&dialog);port->setRange(1,65535);port->setValue(settings.value("network/port",7443).toInt());
    // Remove obsolete settings; the Web password remains memory-only.
    settings.remove("network/fingerprint");settings.remove("network/token");
    auto* token=new QLineEdit(&dialog);token->setEchoMode(QLineEdit::Password);token->setObjectName("networkToken");
    form->addRow(uiText("Device IP", "设备 IP"),host);
    form->addRow(uiText("Data port", "数据端口"),port);
    form->addRow(uiText("Web login password (not saved)", "Web 登录密码（不保存）"),token);
    auto* note=new QLabel(uiText(
      "Use the device Web admin login password. Wi-Fi and Ethernet are supported. No encryption: password and data travel in plaintext; trusted networks only. Camera cap: Ethernet20 FPS, Wi-Fi10 FPS; native lower rates remain lower.",
      "使用设备 Web 管理员登录密码，支持 Wi-Fi 和有线连接。连接不加密，密码及数据明文传输，仅用于可信网络。相机每路上限：有线20 FPS、Wi-Fi10 FPS；原生低帧率保持不变。"),&dialog);
    note->setWordWrap(true);form->addRow(note);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    form->addRow(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,[&]{
      QHostAddress address;const QRegularExpression password(QStringLiteral("^[\\x20-\\x7e]{1,128}$"));
      if(!address.setAddress(host->text().trimmed()) || !address.scopeId().isEmpty() ||
          !password.match(token->text()).hasMatch()) {
        QMessageBox::warning(&dialog,uiText("Invalid connection settings", "连接信息无效"),
          uiText("Enter a numeric IP address and the Web login password.", "请输入有效 IP 和 Web 登录密码。"));return;
      }
      dialog.accept();
    });
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if(dialog.exec()!=QDialog::Accepted)return;
    prism::NetworkOptions options;
    options.host=host->text().trimmed().toStdString();options.port=static_cast<uint16_t>(port->value());
    options.token=token->text().toStdString();token->clear();
    openDevice(&options);
    std::fill(options.token.begin(),options.token.end(),'\0');
    if(client_.isOpen()&&client_.isNetwork()) {
      settings.setValue("network/host",host->text().trimmed());settings.setValue("network/port",port->value());
    }
  }

  void openDevice(const prism::NetworkOptions* network_options=nullptr) {
    if (worker_running_ || wifi_operation_running_ || client_.isOpen()) {
      return;
    }
    operation_controller_.join();
    recording_usb_gate_.reset();

    const int selected = device_selector_->currentIndex();
    if (!network_options && (selected < 0 || selected >= static_cast<int>(devices_.size()))) {
      showOpenDeviceHint(uiText("Camera/IMU", "相机/IMU"));
      return;
    }

    latest_device_versions_valid_ = false;
    bool gps_time_authoritative = false;
    setStatusAppearance(false);
    status_label_->setText(network_options ? uiText("Connecting over TCP", "正在建立网络连接（不加密）") : uiText("Opening USB device", "正在打开 USB 设备"));
    gnss_reception_query_supported_.store(true, std::memory_order_release);
    appendLog(network_options?QStringLiteral("Opening network device through Prism SDK (Web password authentication)"):QStringLiteral("Opening USB device through prism_usb_sdk"));
    try {
      auto opened =
          network_options ? device_session_.openNetwork(*network_options) :
          device_session_.open(static_cast<size_t>(selected));
      if(opened.legacy_model_selected)
        appendLog(QStringLiteral("Device did not report a model; using the 413GSV0 default"));
      maintenance_only_ = opened.maintenance_only;
      capture_model_.store(opened.device_info.device_model);
      const auto& hello = opened.hello;
      const auto& versions = opened.versions;
      const auto& device_info = opened.device_info;
      const auto time_sync_provider = opened.time_sync_provider;
      const auto& gnss_timing = opened.gnss_timing;
      const auto& configuration = opened.configuration;
      const auto& network = opened.network;
      gps_time_authoritative =
          time_sync_provider == TimeSyncProvider::Gps &&
          device_info.sensor_board_time_synced;
      const QString serial = wideToQString(opened.serial_number);
      appendLog(QStringLiteral("Device serial=%1 path=%2")
                    .arg(serial.isEmpty() ? QStringLiteral("(not reported)") : serial)
                    .arg(wideToQString(opened.path)));
      appendLog(QStringLiteral("Agent %1 %2 protocol=%3")
                    .arg(toQString(hello.app))
                    .arg(toQString(hello.version))
                    .arg(hello.protocol_version));
      appendLog(QStringLiteral("Versions agent=%1 sensor-board=%2")
                    .arg(toQString(versions.agent))
                    .arg(toQString(versions.sensor_board)));
      if (maintenance_only_) {
        automatic_device_open_pending_ = false;
        updateDeviceInfo(device_info, time_sync_provider);
        updateDeviceVersions(versions);
        native_camera_control_panel_->clear();
        setStatusAppearance(false);
        status_label_->setText(uiText(
            "Device connected; model unconfirmed. Reopen to select a legacy model, or use device information and upgrade functions.",
            "设备已连接，型号未确认。旧版设备可重新打开并选择型号，也可查看设备信息或使用升级功能。"));
        appendLog(QStringLiteral("Legacy/unknown model: upgrade-only connection; no capture, exposure, GNSS, Wi-Fi or clock initialization"));
        refreshControls();
        return;
      }
      appendLog(QStringLiteral("Network %1 %2")
                    .arg(toQString(network.primary_interface))
                    .arg(toQString(network.ipv4)));
      appendLog(
          QStringLiteral(
              "DeviceInfo serial=%1 USB=%2 IMUs=%3 cameras=%4 "
              "IMU-fps=%5 camera-fps=%6 WiFi=%7 time-source=%8")
              .arg(toQString(device_info.product_serial))
              .arg(QString::fromLatin1(
                  prism_runtime::usbLinkSpeedName(device_info.usb_speed)))
              .arg(device_info.detected_imu_count)
              .arg(device_info.detected_camera_count)
              .arg(device_info.imu_fps)
              .arg(device_info.camera_fps)
              .arg(device_info.wifi.present
                       ? toQString(device_info.wifi.ssid)
                       : QStringLiteral("not-present"))
              .arg(prism_viewer::ui::timeSourceText(time_sync_provider,
                   device_info.sensor_board_online,
                   device_info.sensor_board_time_synced)));
      updateDeviceInfo(device_info, time_sync_provider);
      if (gnss_timing.has_value()) updateGnssTimingStatus(*gnss_timing);
      withClientIo([this]() { queryGnssReceptionStatus(); });
      updateDeviceVersions(versions);
      camera_encoding_panel_->setNetworkCameraMaxFps(client_.networkCameraMaxFps());
      camera_encoding_panel_->setConfiguration(configuration);
      cors_panel_->setDeviceConfiguration(configuration);
      camera_exposure_panel_->setCameraFps(configuration.camera_fps);
      configureCameraTools(device_info.device_model);
      const bool native_control=device_info.device_model==prism::DeviceModel::Prism415RSV0;
      native_camera_control_panel_->clear();
      native_control_available_=opened.native_control_idle.has_value();
      if(native_control) {
        native_camera_control_panel_->setAvailability(native_control_available_,false,false);
        if(opened.native_control_idle)native_camera_control_panel_->setIdle(*opened.native_control_idle);
        else native_camera_control_panel_->setError(uiText(
            "This firmware does not support live exposure/gain controls. Other supported functions remain available.",
            "此固件不支持新版曝光/增益控制，其他已支持功能仍可使用。"));
      } else if(device_info.device_model==prism::DeviceModel::Prism21312V0) {
        mixed_exposure_panel_->clear();
      } else camera_exposure_panel_->setConfiguration(opened.exposure, opened.exposure_limits);
      try {
        updateLidarStatus(client_.lidarStatus());
      } catch (const std::exception& lidar_error) {
        appendLog(QStringLiteral("LiDAR status query failed: %1")
                      .arg(lidar_error.what()));
      }
      try {
        updateLidarNetworkStatus(client_.lidarNetworkStatus(), LidarNetworkOperation::Read);
      } catch (const std::exception& lidar_network_error) {
        appendLog(QStringLiteral("LiDAR network status query failed: %1")
                      .arg(lidar_network_error.what()));
      }
      {queryInitialGnssObservations();queryRtkModuleVersions();}
      status_label_->setText(
          serial.isEmpty() ? uiText("Device open", "设备已打开")
                           : uiText("Device open: %1", "设备已打开：%1").arg(serial));
    } catch (const std::exception& ex) {
      client_.closeDevice();
      setStatusAppearance(true);
      status_label_->setText(uiText("Open failed: %1", "打开失败：%1").arg(ex.what()));
      appendLog(QStringLiteral("Open device failed: %1").arg(ex.what()));
    }
    refreshControls();
    if (client_.isOpen()) {
      if (automatic_device_open_pending_) {
        automatic_device_open_pending_ = false;
        if (gps_time_authoritative) {
          showGpsAuthoritativeTimeSync();
        } else {
          host_time_sync_label_->setText(
              uiText("Host/device clock: unchanged; use Set Device Time to synchronize",
                     "主机/设备时钟：未修改；如需校时请点击“校准设备时间”"));
          host_time_sync_label_->setToolTip(
              uiText("Opening a device never writes its clock automatically.",
                     "打开设备时不会自动写入设备时间。"));
          host_time_sync_label_->setStyleSheet(QStringLiteral(
              "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
              "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
          appendLog(QStringLiteral(
              "Device opened without automatic Host time synchronization"));
        }
        startWifiHotspotOperation(std::nullopt);
      } else {
        startWifiHotspotOperation(std::nullopt);
      }
    }
  }

  void closeDevice() {
    if (time_sync_running_ || wifi_operation_running_ ||
        camera_exposure_operation_running_ ||
        camera_encoding_operation_running_) {
      return;
    }
    if (latest_cors_status_.phase !=
        prism_viewer::cors::CorsSessionPhase::Disconnected) {
      stopCorsSession();
    } else {
      cors_session_.stop();
    }
    if (worker_running_) {
      appendLog(QStringLiteral("Close requested; stopping active streams first"));
      stopWorker();
    } else if (operation_controller_.joinable()) {
      operation_controller_.join();
    }
    if (dataset_recorder_.isActive()) stopImuRecording();
    if (client_.isOpen()) {
      withClientIo([this]() { client_.closeDevice(); });
      appendLog(QStringLiteral("Device connection closed"));
    }
    latest_device_info_valid_ = false;
    maintenance_only_ = false;
    latest_time_sync_provider_ = TimeSyncProvider::Unsynced;
    latest_gnss_timing_status_.reset();
    latest_device_versions_valid_ = false;
    latest_rk_heartbeat_time_us_ = 0;
    {
      std::lock_guard<std::mutex> lock(rtk_telemetry_mutex_);
      latest_rtk_correction_status_.reset();
    }
    requested_lidar_model_.store(
        static_cast<int>(prism::LidarModel::None),
        std::memory_order_release);
    device_info_panel_->setDeviceOpen(false);
    camera_encoding_panel_->setDeviceOpen(false);
    camera_exposure_panel_->setDeviceOpen(false);
    time_sync_label_->setText(uiText("Time sync: device closed", "时间同步：设备已关闭"));
    host_time_sync_label_->setText(
        uiText("Host/device clock: device closed",
               "主机/设备时钟：设备已关闭"));
    setStatusAppearance(false);
    status_label_->setText(uiText("Device closed", "设备已关闭"));
    wifi_hotspot_panel_->setDeviceOpen(false);
    cors_panel_->setDeviceOpen(false);
    if (lidar_point_cloud_widget_ != nullptr) {
      lidar_point_cloud_widget_->clearPoints();
    }
    if (lidar_status_label_ != nullptr) {
      lidar_status_label_->setText(
          uiText("LiDAR: device closed", "雷达：设备已关闭"));
    }
    refreshControls();
  }

  void refreshDeviceInfo() {
    if (!client_.isOpen()) {
      showOpenDeviceHint(uiText("Device Info", "设备信息"));
      return;
    }
    if (worker_running_ || time_sync_running_ ||
        wifi_operation_running_ || camera_exposure_operation_running_ ||
        camera_encoding_operation_running_ || cors_session_.active() ||
        upgrade_running_ ||
        client_.streamTransferActive()) {
      return;
    }

    try {
      const auto status = readDeviceInfo(client_);
      const auto gnss_timing = client_.gnssTimingStatus();
      updateDeviceInfo(status.info, status.time_sync_provider);
      updateGnssTimingStatus(gnss_timing);
      withClientIo([this]() { queryGnssReceptionStatus(); });
      appendLog(QStringLiteral("DeviceInfo refreshed; time-source=%1")
                    .arg(prism_viewer::ui::timeSourceText(status.time_sync_provider,
                         status.info.sensor_board_online,
                         status.info.sensor_board_time_synced)));
    } catch (const std::exception& ex) {
      const QString error = QString::fromUtf8(ex.what());
      if (device_info_panel_ != nullptr) {
        device_info_panel_->setError(error);
      }
      appendLog(QStringLiteral("DeviceInfo refresh failed: %1").arg(error));
    }
  }

  void queryRtkModuleVersions() {
    std::optional<prism::TimeSyncRtkVersions> versions;
    try { versions=withClientIo([this] { return client_.timeSyncRtkVersions(); }); }
    catch(const std::exception&) {} // Old Agent/offline module: show unavailable.
    cors_panel_->setRtkModuleVersions(versions);
    device_info_panel_->setRtkModuleVersions(versions);
  }

  void refreshDeviceVersions() {
    if (!client_.isOpen()) {
      showOpenDeviceHint(uiText("Versions", "版本"));
      return;
    }
    if (worker_running_ || time_sync_running_ ||
        wifi_operation_running_ || camera_exposure_operation_running_ ||
        camera_encoding_operation_running_ || cors_session_.active() ||
        upgrade_running_ ||
        client_.streamTransferActive()) {
      return;
    }

    try {
      const auto versions = client_.deviceVersions();
      updateDeviceVersions(versions);
      queryRtkModuleVersions();
      appendLog(QStringLiteral("Versions refreshed: agent=%1 sensor-board=%2")
                    .arg(toQString(versions.agent))
                    .arg(toQString(versions.sensor_board)));
    } catch (const std::exception& ex) {
      const QString error = QString::fromUtf8(ex.what());
      if (device_info_panel_ != nullptr) {
        device_info_panel_->setVersionError(error);
      }
      latest_device_versions_valid_ = false;
      appendLog(QStringLiteral("Version refresh failed: %1").arg(error));
    }
    refreshControls();
  }

  void startCapture() {
    if (maintenance_only_) {
      appendLog(QStringLiteral("Capture unavailable in upgrade-only mode; upgrade and reopen to read the device model"));
      return;
    }
    if (worker_running_ || time_sync_running_ ||
        wifi_operation_running_ || camera_exposure_operation_running_ ||
        camera_encoding_operation_running_ ||
        !client_.isOpen()) {
      if (!client_.isOpen()) {
        showOpenDeviceHint(uiText("Capture", "采集"));
      }
      return;
    }
    prism::LidarModel requested_lidar_model = prism::LidarModel::None;
    if (lidar_enabled_checkbox_->isChecked()) {
      requested_lidar_model = static_cast<prism::LidarModel>(
          lidar_model_selector_->currentData().toInt());
      if (!prism::isLivoxModel(requested_lidar_model) &&
          requested_lidar_model != prism::LidarModel::Xt32) {
        QMessageBox::warning(
            this, uiText("LiDAR model required", "需要选择雷达型号"),
            uiText("Select Mid-360, Mid-360S, Mid-360L or PandarXT-32 before starting capture. "
                   "The Agent will not choose a model automatically.",
                   "开始采集前请选择 Mid-360、Mid-360S、Mid-360L 或 PandarXT-32。Agent 不会自动选择型号。"));
        tabs_->setCurrentWidget(lidar_page_);
        return;
      }
    }
    requested_lidar_model_.store(
        static_cast<int>(requested_lidar_model), std::memory_order_release);
    operation_controller_.join();

    stop_requested_ = false;
    worker_running_ = true;
    resetUi();
    setRunningUi(true);
    setStatusAppearance(true);
    status_label_->setText(
        uiText("Waiting for the RK/sensor-board link before capture",
               "等待 RK 与 sensor-board 连接后再开始采集"));
    appendLog(QStringLiteral(
        "Capture requested; waiting for DeviceInfo to report an online sensor-board before "
        "starting camera or IMU streams"));
    if (requested_lidar_model != prism::LidarModel::None) {
      appendLog(QStringLiteral("LiDAR requested with explicit model=%1")
                    .arg(QString::fromLatin1(prism::lidarModelName(requested_lidar_model))));
    }

    operation_controller_.start([this]() { workerMain(); });
  }

  bool gpsTimeIsAuthoritative() const {
    return latest_device_info_valid_ &&
           latest_time_sync_provider_ == TimeSyncProvider::Gps &&
           latest_device_info_.sensor_board_time_synced;
  }

  void showGpsAuthoritativeTimeSync() {
    host_time_sync_label_->setText(
        uiText("GPS is the authoritative time source; Host time sync is disabled",
               "GPS 是权威时间源；已禁用主机校时"));
    host_time_sync_label_->setToolTip(
        uiText("Sensor Board is locked to external GNSS NMEA/PPS. RK follows "
               "Sensor Board PPS, so Viewer will not overwrite time from the Host.",
               "Sensor Board 已锁定外部 GNSS NMEA/PPS，RK 跟随 Sensor Board PPS；"
               "Viewer 不会再用主机时间覆盖该时间源。"));
    host_time_sync_label_->setStyleSheet(QStringLiteral(
        "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
        "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
    setStatusAppearance(false);
    status_label_->setText(
        uiText("GPS time source active; Host synchronization skipped",
               "GPS 时间源已生效；已跳过主机校时"));
    appendLog(QStringLiteral(
        "Host time synchronization skipped: external GPS is authoritative"));
    refreshControls();
  }

  void startHostTimeSync(bool automatic = false) {
    if (!client_.isOpen()) {
      showOpenDeviceHint(uiText("Time synchronization", "时间同步"));
      return;
    }
    if (gpsTimeIsAuthoritative()) {
      showGpsAuthoritativeTimeSync();
      if (automatic) startWifiHotspotOperation(std::nullopt);
      return;
    }
    if (worker_running_ || time_sync_running_ ||
        wifi_operation_running_ || camera_exposure_operation_running_ ||
        camera_encoding_operation_running_ || cors_session_.active() ||
        client_.streamTransferActive()) {
      QMessageBox::warning(
          this, uiText("Time synchronization unavailable", "无法进行时间同步"),
          uiText("Stop camera and IMU transfer before synchronizing time.",
                 "请先停止相机和 IMU 传输，再进行时间同步。"));
      return;
    }
    operation_controller_.join();

    time_sync_running_ = true;
    host_time_sync_label_->setText(
        automatic
            ? uiText("Automatic time sync: sending Host UTC to Sensor Board; RK follows board PPS...",
                     "自动时间同步：正在将主机 UTC 交给 Sensor Board，RK 随板端 PPS 同步……")
            : uiText("Measuring Host offset before scheduling Sensor Board UTC/PPS...",
                     "正在测量主机偏差，随后调度 Sensor Board UTC/PPS……"));
    host_time_sync_label_->setStyleSheet(QStringLiteral(
        "background: #eff8ff; color: #175cd3; border: 1px solid #b2ddff;"
        "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
    setStatusAppearance(false);
    status_label_->setText(
        automatic
            ? uiText("Automatically synchronizing the device clock before capture",
                     "正在采集前自动同步设备时钟")
            : uiText("Synchronizing RK from Sensor Board PPS while streams are idle",
                     "正在空闲状态下让 RK 从 Sensor Board PPS 同步"));
    appendLog(automatic
                  ? QStringLiteral(
                        "Startup Host -> SensorBoard -> RK -> Ethernet-PHC "
                        "synchronization started (streams idle; RTC optional)")
                  : QStringLiteral(
                        "Host -> SensorBoard -> RK -> Ethernet-PHC "
                        "synchronization started (streams idle; RTC optional)"));
    refreshControls();

    operation_controller_.start([this, automatic]() {
      try {
        const auto result = client_.synchronizeSystemTime(12, 6, 1000);
        post([this, result, automatic]() {
          const QString before_sign = result.before.offset_us >= 0
                                   ? QStringLiteral("+")
                                   : QString();
          const QString after_sign = result.after.offset_us >= 0
                                  ? QStringLiteral("+")
                                  : QString();
          host_time_sync_label_->setText(
              uiText(automatic
                         ? "Automatic time sync succeeded: before=%1%2 us | residual=%3%4 us "
                           "| PHC=%5 | RTC=%6 | passes=%7"
                         : "RK clock synchronized: before=%1%2 us | residual=%3%4 us "
                           "| PHC=%5 | RTC=%6 | passes=%7",
                     automatic
                         ? "自动时间同步成功：校准前=%1%2 us | 剩余偏差=%3%4 us "
                           "| PHC=%5 | RTC=%6 | 校准次数=%7"
                         : "RK 时钟已同步：校准前=%1%2 us | 剩余偏差=%3%4 us "
                           "| PHC=%5 | RTC=%6 | 校准次数=%7")
                  .arg(before_sign)
                  .arg(result.before.offset_us)
                  .arg(after_sign)
                  .arg(result.after.offset_us)
                  .arg(result.ptp_hardware_clock_set
                           ? QStringLiteral("OK")
                           : QStringLiteral("failed"))
                  .arg(result.hardware_clock_set
                           ? toQString(result.rtc_device)
                           : uiText("not installed (optional)",
                                    "未安装（可选）"))
                  .arg(result.correction_passes));
          host_time_sync_label_->setToolTip(
              uiText("Host UTC was scheduled in Sensor Board. Sensor Board generated "
                     "PPS/UTC for RK; chrony synchronized CLOCK_REALTIME, phc2sys "
                     "aligned Ethernet PHC, and the optional RTC was reported separately.",
                     "主机 UTC 已调度到 Sensor Board；板端生成 PPS/UTC 给 RK，chrony 同步 "
                     "CLOCK_REALTIME，phc2sys 对齐以太网 PHC；可选 RTC 状态单独显示。"));
          host_time_sync_label_->setStyleSheet(QStringLiteral(
              "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
              "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
          setStatusAppearance(false);
          status_label_->setText(
              automatic
                  ? uiText("Automatic device time synchronization succeeded",
                           "设备时间自动同步成功")
                  : uiText("RK synchronized from Sensor Board; PHC aligned",
                           "RK 已从 Sensor Board 同步，PHC 已对齐"));
          appendLogLine(
              QDateTime::currentDateTime().toString(
                  QStringLiteral("HH:mm:ss.zzz ")) +
              QStringLiteral(
                  "RK clock sync complete before=%1 us correction=%2 us "
                  "residual=%3 us PHC=%4 RTC=%5 passes=%6 verified=%7")
                  .arg(result.before.offset_us)
                  .arg(result.applied_correction_us)
                  .arg(result.after.offset_us)
                  .arg(result.ptp_hardware_clock_set ? 1 : 0)
                  .arg(result.hardware_clock_set
                           ? toQString(result.rtc_device)
                           : QStringLiteral("not-present"))
                  .arg(result.correction_passes)
                  .arg(result.verified ? 1 : 0));
          time_sync_running_ = false;
          refreshControls();
          if (automatic && client_.isOpen()) {
            startWifiHotspotOperation(std::nullopt);
          }
        });
      } catch (const std::exception& ex) {
        const QString error = toQString(ex.what());
        post([this, error, automatic]() {
          host_time_sync_label_->setText(
              uiText(automatic
                         ? "Automatic time sync failed: %1; use Set Device Time to retry"
                         : "Host/device clock: synchronization failed: %1",
                     automatic
                         ? "自动时间同步失败：%1；可使用“校准设备时间”重试"
                         : "主机/设备时钟：同步失败：%1")
                  .arg(error));
          host_time_sync_label_->setStyleSheet(QStringLiteral(
              "background: #fef3f2; color: #b42318; border: 1px solid #fecdca;"
              "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
          setStatusAppearance(true);
          status_label_->setText(
              automatic
                  ? uiText("Automatic time synchronization failed; capture remains available",
                           "自动时间同步失败；仍可使用采集功能")
                  : uiText("Time synchronization failed", "时间同步失败"));
          appendLogLine(
              QDateTime::currentDateTime().toString(
                  QStringLiteral("HH:mm:ss.zzz ")) +
              QStringLiteral("RK system/RTC sync failed: %1").arg(error));
          time_sync_running_ = false;
          refreshControls();
          if (automatic && client_.isOpen()) {
            startWifiHotspotOperation(std::nullopt);
          }
        });
      }
    });
  }

  void stopCapture() {
    stop_requested_ = true;
    appendLog(QStringLiteral("Stopping streams"));
    /*
     * Let the USB worker begin quiescing camera and IMU immediately. Dataset
     * finalization can otherwise spend seconds draining a slow disk while the
     * board continues to stream and the GUI appears frozen.
     */
    if (dataset_recorder_.isActive()) stopImuRecording();
    if (auto raw=rawRecording()) raw->finish();
  }

  std::shared_ptr<prism_viewer::dataset::Raw8Recorder> rawRecording() const {
    return std::atomic_load(&raw_recorder_);
  }
  bool rawRecordingActive() const {
    const auto raw=rawRecording();return raw&&!raw->status().done;
  }
  void showRecordingLossWarning(const QString& title,const QString& warning){
    recording_drop_banner_->setText(warning);recording_drop_banner_->show();
    imu_record_status_label_->setText(title+QStringLiteral("\n")+warning);
    imu_record_status_label_->setStyleSheet(prism_viewer::ui::recordingLossStyle());
    if(!recording_drop_notified_){recording_drop_notified_=true;appendLog(warning);}
  }
  void pollRawRecording() {
    const auto raw=rawRecording();if(!raw)return;
    auto status=raw->status();
    if(!raw_aux_error_.empty()&&status.error.empty())status.error="Auxiliary streams: "+raw_aux_error_;
    const uint64_t dropped=std::accumulate(status.dropped.begin(),status.dropped.end(),uint64_t(0));
    const auto title=!status.error.empty()?uiText("Camera recording failed", "相机录制失败"):
      status.done&&raw_aux_finalized_?(dropped?uiText("Recording saved with dropped images", "录制已保存，但存在丢帧"):
        uiText("Recording saved; camera data and IMU verified", "录制已保存；相机与 IMU 数据已校验")):
      status.closing?uiText("Finishing camera recording", "正在完成相机录制收尾"):
      uiText("Recording original camera data", "正在录制原始相机数据");
    imu_record_status_label_->setText(title+QStringLiteral(" · %1/%2/%3/%4 · %5 MiB\n%6")
      .arg(status.frames[0]).arg(status.frames[1]).arg(status.frames[2]).arg(status.frames[3])
      .arg(double(status.bytes)/1048576.0,0,'f',1)
      .arg(!status.error.empty()?toQString(status.error):dropped?
        uiText("WARNING: disk queue overflow, %1 whole frames dropped", "警告：写盘队列溢出，已丢弃 %1 个完整帧").arg(dropped):
        uiText("Original per-image timing retained; see each frame's timing mode", "保留各帧原始时标；详见每帧时间类型")));
    imu_record_status_label_->setText(imu_record_status_label_->text()+
      QStringLiteral("\nIMU: %1/%2 samples (received %3/%4)")
        .arg(status.imu_samples[0]).arg(status.imu_samples[1])
        .arg(status.imu_received[0]).arg(status.imu_received[1]));
    imu_record_status_label_->setStyleSheet((dropped||!status.error.empty())?
      QStringLiteral("background:#fffaeb;color:#b54708;padding:4px;"):
      QStringLiteral("background:#ecfdf3;color:#027a48;padding:4px;"));
    if(dropped)showRecordingLossWarning(title+(status.error.empty()?QString{}:QStringLiteral("\n")+toQString(status.error)),
        prism_viewer::ui::RecordingCameraLoss{status.dropped}.warning());
    if(raw_record_status_label_){
      raw_record_status_label_->setText(imu_record_status_label_->text());
      raw_record_status_label_->setStyleSheet(imu_record_status_label_->styleSheet());
    }
    imu_record_stop_button_->setEnabled(!status.closing&&!status.done);
  }
  void startRawRecording(const QString& parent) {
    if(!worker_running_||rawRecordingActive()||dataset_recorder_.isActive())throw std::runtime_error("Profile capture not ready or recorder busy");
    const auto info=runCorsUsbCommand([this]{return client_.deviceInfo();});
    recording_usb_gate_.observe(info.usb_speed,std::chrono::steady_clock::now());
    if(!worker_running_||!recordingLinkAllowed(client_.isOpen()))
      throw std::runtime_error(recordingUsbRequirement().toStdString());
    startProfileRecordingSession(parent,info);
  }

  void startProfileRecordingSession(const QString& parent,const prism::DeviceInfo& info) {
    if(info.device_model!=capture_model_.load()||!prism_viewer::usesProfileCapture(info.device_model))
      throw std::runtime_error("Recording device model changed; reconnect before recording");
    // This is configuration, not a fabricated measurement. Individual source
    // timestamps remain authoritative; absent lanes/IMUs are not prerequisites.
    prism_viewer::dataset::Raw8RecordingOptions options;options.fps=info.camera_fps;
    options.device_model=prism::deviceModelName(info.device_model);
    options.device_serial=info.product_serial;
    options.record_any_imu=true;options.require_all_cameras=false;
    options.companion_streams=true;
    options.reserve_bytes=8ull*1024*1024*1024;
    options.imu_timestamp_domain="source-preserved-see-per-sample-flags";
    auto raw=std::make_shared<prism_viewer::dataset::Raw8Recorder>(toFilesystemPath(parent),options);
    DatasetRecorder::ReceivedStreamsPolicy policy{true,true,options.device_model,options.device_serial};
    std::string error;
    if(!dataset_recorder_.start(raw->status().root,false,DatasetRecordingMode::Full,true,
          datasetTimestampDomainForProvider(latest_time_sync_provider_),&error,0,true,&policy)){
      raw->finish("Auxiliary stream writer initialization failed: "+error);
      throw std::runtime_error(error);
    }
    raw_aux_error_.clear();raw_aux_finalized_=false;
    recorded_dataset_root_=fromFilesystemPath(raw->status().root);
    recording_drop_notified_=false;
    recording_drop_banner_->clear();recording_drop_banner_->hide();
    std::atomic_store(&raw_recorder_,std::move(raw));
    dataset_recorder_.appendTimeSync(info,latest_time_sync_provider_,latest_rk_heartbeat_time_us_);
    imu_record_status_label_->setProperty("ready_text",QString{});
    appendLog(QStringLiteral("All-received recording started: %1 original camera data + onboard IMU + LiDAR + GNSS/RTK; configured camera FPS=%2; root=%3")
        .arg(QString::fromStdString(options.device_model)).arg(info.camera_fps).arg(recorded_dataset_root_));
    pollRawRecording();refreshControls();
  }

  void startImuRecording(DatasetRecordingMode mode) {
    try {
      startImuRecordingImpl(mode);
    } catch (const std::exception& exception) {
      const QString detail = toQString(exception.what());
      appendLog(QStringLiteral("Dataset recording start failed: %1")
                    .arg(detail));
      QMessageBox::critical(
          this, uiText("Dataset recording failed", "数据集录制失败"),
          uiText("Unable to start recording: %1", "无法开始录制：%1")
              .arg(detail));
      refreshControls();
    } catch (...) {
      appendLog(QStringLiteral(
          "Dataset recording start failed: unknown exception"));
      QMessageBox::critical(
          this, uiText("Dataset recording failed", "数据集录制失败"),
          uiText("Unable to start recording because of an unexpected error.",
                 "发生意外错误，无法开始录制。"));
      refreshControls();
    }
  }

  void startImuRecordingImpl(DatasetRecordingMode mode) {
    if(profilePreviewEnabled()&&mode==DatasetRecordingMode::Full) {
      if(!recordingLinkAllowed(client_.isOpen()))throw std::runtime_error(recordingUsbRequirement().toStdString());
      auto directory_options=QFileDialog::Options(QFileDialog::ShowDirsOnly);
#ifndef Q_OS_MAC
      directory_options|=QFileDialog::DontUseNativeDialog;
#endif
      // macOS: use the system directory panel. Qt6.8's widget-tree dialog
      // crashed in QAccessibleCache during destruction under accessibility.
      const auto parent=QFileDialog::getExistingDirectory(this,uiText("Select recording parent", "选择录制父目录"),
        QDir::homePath(),directory_options);
      if(!parent.isEmpty())startRawRecording(parent);
      return;
    }
    if (!worker_running_ || dataset_recorder_.isActive()) return;
    if (!recordingLinkAllowed(client_.isOpen())) {
      throw std::runtime_error(recordingUsbRequirement().toStdString());
    }

    auto directory_options=QFileDialog::Options(QFileDialog::ShowDirsOnly);
#ifndef Q_OS_MAC
    directory_options|=QFileDialog::DontUseNativeDialog;
#endif
    const QString selected_directory = QFileDialog::getExistingDirectory(
        this,
        mode == DatasetRecordingMode::ImuOnly
            ? uiText("Select IMU recording directory", "选择 IMU 录制目录")
            : uiText("Select dataset recording directory", "选择数据集录制目录"),
        QDir::homePath(),
        directory_options);
    if (selected_directory.isEmpty()) return;
    /*
     * A modal directory dialog runs a nested event loop. Capture may stop
     * while it is open, so do not create an orphan recording session after
     * the user returns from the dialog.
     */
    if (!worker_running_ || dataset_recorder_.isActive()) {
      appendLog(QStringLiteral(
          "Dataset recording request cancelled because capture stopped"));
      refreshControls();
      return;
    }
    const QDir output_directory(selected_directory);
    bool existing_dataset =
        QFileInfo::exists(
            output_directory.filePath(QStringLiteral("imu0.tum"))) ||
        QFileInfo::exists(
            output_directory.filePath(QStringLiteral("imu1.tum"))) ||
        QFileInfo::exists(
            output_directory.filePath(QStringLiteral("lidar.tum"))) ||
        QFileInfo::exists(
            output_directory.filePath(QStringLiteral("lidar_imu.tum"))) ||
        QFileInfo::exists(
            output_directory.filePath(QStringLiteral("gps_rtk.csv"))) ||
        QFileInfo::exists(
            output_directory.filePath(QStringLiteral("rover_rtcm.bin"))) ||
        QFileInfo::exists(
            output_directory.filePath(QStringLiteral("rover_rtcm.csv"))) ||
        QFileInfo::exists(
            output_directory.filePath(QStringLiteral("base_rtcm.bin"))) ||
        QFileInfo::exists(
            output_directory.filePath(QStringLiteral("base_rtcm.csv"))) ||
        QFileInfo::exists(
            output_directory.filePath(QStringLiteral("time_sync.csv"))) ||
        QFileInfo::exists(
            output_directory.filePath(QStringLiteral("dataset.info"))) ||
        !output_directory.entryList(
             {QStringLiteral("camera-data-*.bin"),
              QStringLiteral("lidar-data-*.bin")},
             QDir::Files)
             .isEmpty();
    for (int camera = 0; camera < 4; ++camera) {
      existing_dataset =
          existing_dataset ||
          QFileInfo::exists(output_directory.filePath(
              QStringLiteral("cam%1.tum").arg(camera))) ||
          QDir(output_directory.filePath(
                   QStringLiteral("cam%1").arg(camera)))
              .exists();
    }
    bool overwrite = false;
    for (const auto& name : prism_gnss_dataset::fileNames()) {
      existing_dataset = existing_dataset || QFileInfo::exists(
          output_directory.filePath(QString::fromStdString(name)));
    }
    if (existing_dataset) {
      const QString overwrite_message =
          mode == DatasetRecordingMode::ImuOnly
              ? uiText(
                    "This directory already contains a Prism dataset. "
                    "Replace it with an IMU-only recording? Existing camera "
                    "LiDAR point/IMU, and GPS/RTK data in this directory will be "
                    "removed.\n%1",
                    "该目录已经包含 Prism 数据集。是否替换为仅 IMU 录制？"
                    "目录中已有的相机、雷达点云、雷达 IMU 和 GPS/RTK 数据将被"
                    "删除。\n%1")
                    .arg(selected_directory)
              : uiText(
                    "This directory already contains a Prism dataset. Replace "
                    "onboard IMU, camera, LiDAR point, and LiDAR IMU data "
                    "plus GPS/RTK data and indexes?\n%1",
                    "该目录已经包含 Prism 数据集。是否替换 imu0.tum、"
                    "imu1.tum、cam0...cam3 图像、雷达点云、雷达 IMU、"
                    "GPS/RTK 数据及索引？\n%1")
                    .arg(selected_directory);
      const auto answer = QMessageBox::question(
          this, uiText("Overwrite dataset?", "覆盖数据集？"),
          overwrite_message,
          QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
      if (answer != QMessageBox::Yes) return;
      overwrite = true;
    }

    // Both directory/overwrite dialogs run nested event loops. Recheck the
    // current link after both have closed, before creating or replacing files.
    if (!worker_running_ || dataset_recorder_.isActive()) return;
    std::string recording_device_serial;
    auto recording_model = capture_model_.load();
    try {
      const auto info = runCorsUsbCommand([this]() { return client_.deviceInfo(); });
      recording_device_serial=info.product_serial;
      recording_model = prism_viewer::refresh413Model(recording_model, info.device_model);
      recording_usb_gate_.observe(info.usb_speed, std::chrono::steady_clock::now());
    } catch (...) {
      recording_usb_gate_.reset();
      throw std::runtime_error(recordingUsbRequirement().toStdString());
    }
    if (!worker_running_ || !recordingLinkAllowed(client_.isOpen())) {
      throw std::runtime_error(recordingUsbRequirement().toStdString());
    }

    const auto lidar_model = static_cast<prism::LidarModel>(
        requested_lidar_model_.load(std::memory_order_acquire));
    const bool record_lidar_streams =
        lidar_model != prism::LidarModel::None &&
        (mode != DatasetRecordingMode::ImuOnly || lidar_model != prism::LidarModel::Xt32);
    const DatasetTimestampDomain timestamp_domain =
        datasetTimestampDomainForProvider(latest_time_sync_provider_);
    DatasetRecorder::ReceivedStreamsPolicy policy{true,false,prism::deviceModelName(recording_model),recording_device_serial};
    std::string error;
    if (!dataset_recorder_.start(toFilesystemPath(selected_directory),
                                 overwrite, mode, record_lidar_streams,
                                 timestamp_domain, &error, 0,
                                 true, &policy)) {
      QMessageBox::critical(
          this, uiText("Dataset recording failed", "数据集录制失败"),
          uiText("Unable to start recording: %1", "无法开始录制：%1")
              .arg(toQString(error)));
      return;
    }
    dataset_recorder_.appendTimeSync(
        latest_device_info_, latest_time_sync_provider_,
        latest_rk_heartbeat_time_us_);
    std::atomic_store(&raw_recorder_,std::shared_ptr<prism_viewer::dataset::Raw8Recorder>{});
    recording_drop_notified_=false;
    recording_drop_banner_->clear();recording_drop_banner_->hide();
    recorded_dataset_root_ = selected_directory;
    if (mode == DatasetRecordingMode::ImuOnly) {
      imu_record_status_label_->setText(
          record_lidar_streams
              ? uiText("Recording onboard IMU0/IMU1 + LiDAR IMU + raw RTCM "
                       "+ time sync",
                       "正在录制板载 IMU0/IMU1 + 雷达 IMU + raw RTCM + 时间同步")
              : uiText("Recording onboard IMU0/IMU1 + raw RTCM + time sync",
                       "正在录制板载 IMU0/IMU1 + raw RTCM + 时间同步"));
    } else {
      imu_record_status_label_->setText(
          lidar_model == prism::LidarModel::Xt32
              ? uiText("Recording 4 cameras + onboard IMU + XT32 points + raw RTCM + time sync",
                       "正在录制四路相机 + 板载 IMU + XT32 点云 + raw RTCM + 时间同步")
              : record_lidar_streams
              ? uiText("Recording 4 cameras + onboard IMU0/IMU1 + "
                       "LiDAR points + LiDAR IMU + raw RTCM + time sync",
                       "正在录制四路相机 + 板载 IMU0/IMU1 + 雷达点云 + "
                       "雷达 IMU + raw RTCM + 时间同步")
              : uiText("Recording 4 cameras + onboard IMU0/IMU1 + raw RTCM "
                       "+ time sync",
                       "正在录制四路相机 + 板载 IMU0/IMU1 + raw RTCM + 时间同步"));
    }
    imu_record_status_label_->setText(mode==DatasetRecordingMode::Full?
      uiText("Recording all received camera / IMU / LiDAR / GNSS / RTK data", "正在录制实际收到的相机 / IMU / 雷达 / GNSS / RTK 数据"):
      uiText("Recording received IMU and GNSS/RTK data", "正在录制实际收到的 IMU 与 GNSS/RTK 数据"));
    imu_record_status_label_->setProperty("ready_text", imu_record_status_label_->text());
    imu_record_status_label_->setToolTip(QString());
    imu_record_status_label_->setStyleSheet(QStringLiteral(
        "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
        "border-radius: 5px; padding: 4px 8px; font-weight: 700;"));
    appendLog(QStringLiteral(
                  "Dataset recording started: mode=%1 lidar_imu=%2 root=%3")
                  .arg(mode == DatasetRecordingMode::ImuOnly
                           ? QStringLiteral("imu-only")
                           : QStringLiteral("full"))
                  .arg(record_lidar_streams ? 1 : 0)
                  .arg(selected_directory));
    refreshControls();
  }

  bool recordingLinkAllowed(bool connected) const {
    return client_.isNetwork()?recording_usb_gate_.allowsNetwork(connected):recording_usb_gate_.allows(connected);
  }

  QString recordingUsbRequirement() const {
    if(client_.isNetwork())return uiText("Network recording requires a live connection and fresh DeviceInfo. Reconnect if unavailable; bandwidth may limit frame rate.",
      "网络录制需要有效连接和最新设备状态。状态不可用时请重新连接；帧率受网络带宽限制。");
    return uiText(
        "Viewer recording requires a confirmed USB 3.0 or faster connection. "
        "USB 2.0, disconnected, unknown or stale link status is not allowed. "
        "Check the USB cable/port and refresh Device Info or reconnect.",
        "Viewer 录制需要确认连接为 USB 3.0 或更高速度。USB 2.0、断开、"
        "速度未知或状态过期时不允许录制。请检查 USB 线缆和接口，"
        "刷新设备信息或重新连接。");
  }

  void refreshRecordingControls(bool connected, bool running) {
    if (imu_record_start_button_ == nullptr) return;
    const bool allowed = recordingLinkAllowed(connected);
    const bool enabled = running && !dataset_recorder_.isActive() && !rawRecordingActive() && allowed;
    imu_record_start_button_->setEnabled(enabled);
    for (auto* action : imu_record_start_button_->menu()->actions())
      action->setEnabled(enabled);
    const auto actions=imu_record_start_button_->menu()->actions();
    if(!actions.isEmpty())actions.front()->setText(uiText("All received streams...", "全部收到的数据流..."));
    if(client_.isNetwork()) {
      imu_record_start_button_->setToolTip(allowed?uiText("Record original received data over the network; throughput/frame rate is not guaranteed.", "通过网络录制收到的原始数据，不承诺与USB相同吞吐/帧率。") : recordingUsbRequirement());
      return;
    }
    imu_record_start_button_->setToolTip(allowed
        ? uiText("USB 3.x confirmed. Record a full dataset or IMU-only dataset.",
                 "已确认 USB 3.x 连接，可录制完整数据集或仅 IMU 数据集。")
        : recordingUsbRequirement());
  }

  void enforceRecordingUsbLink() {
    const auto raw=rawRecording();
    const auto raw_status=raw?raw->status():prism_viewer::dataset::Raw8RecordingStatus{};
    // Link freshness gates incoming data, not local fsync/CRC readback after
    // Stop. Capture may be closed while that bounded finalization continues.
    const bool raw_receiving=raw&&!raw_status.closing&&!raw_status.done;
    if (!(dataset_recorder_.isActive()||raw_receiving) || recordingLinkAllowed(client_.isOpen())) return;
    // Do not query/drain more USB data on an unconfirmed link. Finalize files
    // already received; capture remains independent and is not stopped here.
    if(raw_receiving)raw->finish("Recording connection is no longer confirmed; recording stopped");
    stopImuRecording(false);
    const QString reason = client_.isNetwork()?uiText("Recording stopped: network connection/status is unavailable.", "录制已停止：网络连接或设备状态不可用。") : uiText(
        "Recording stopped: USB 3.x connection is no longer confirmed.",
        "录制已停止：当前无法确认 USB 3.x 连接。");
    appendLog(reason);
    imu_record_status_label_->setText(reason + QStringLiteral("\n") +
                                     imu_record_status_label_->text());
    imu_record_status_label_->setToolTip(recordingUsbRequirement());
    imu_record_status_label_->setStyleSheet(QStringLiteral(
        "background: #fffaeb; color: #b54708; border: 1px solid #fedf89;"
        "border-radius: 5px; padding: 4px 8px; font-weight: 600;"));
  }

  void stopImuRecording(bool drain_gnss = true) {
    if(drain_gnss && dataset_recorder_.isActive()) {
      try {
        withClientIo([this] {
          const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(1);
          for(unsigned i=0;i<16;++i) {
            const auto now=std::chrono::steady_clock::now();
            auto raw=client_.gnssRaw(gnss_raw_cursor_,gnss_raw_session_);
            gnss_raw_cursor_=raw.cursor;gnss_raw_session_=raw.session;
            bool more=raw.more;dataset_recorder_.appendGnssRaw(std::move(raw),now);
            if(!more) return;
            if(std::chrono::steady_clock::now()>=limit) break;
          }
          dataset_recorder_.appendGnssRaw({},std::chrono::steady_clock::now(),true);
        });
      } catch(const std::exception&) {
        dataset_recorder_.appendGnssRaw({},std::chrono::steady_clock::now(),true);
      }
    }
    const DatasetRecordingSummary summary = dataset_recorder_.stop();
    if(auto raw=rawRecording();raw&&!raw_aux_finalized_){
      raw_aux_error_=summary.had_session&&!summary.success?summary.error:std::string{};
      raw_aux_finalized_=true;
      raw->finish(raw_aux_error_.empty()?std::string{}:"Auxiliary streams: "+raw_aux_error_);
      appendLog(QStringLiteral("Auxiliary recording finalized: success=%1 LiDAR batches=%2/IMU=%3 RTCM rover=%4/base=%5 bytes; %6")
        .arg(summary.success).arg(summary.lidar_batch_count).arg(summary.lidar_imu_sample_count)
        .arg(summary.rover_rtcm_byte_count).arg(summary.base_rtcm_byte_count).arg(toQString(raw_aux_error_)));
      pollRawRecording();refreshControls();return;
    }
    if (!summary.had_session) return;

    if (summary.success) {
      if (summary.mode == DatasetRecordingMode::ImuOnly) {
        imu_record_status_label_->setText(
            uiText("Saved IMU only: onboard %1/%2, LiDAR %3 samples, "
                   "time sync %4 "
                   "snapshots (%5 switches), unsynced dropped %6",
                   "仅 IMU 已保存：板载 %1/%2，雷达 %3 个样本，时间同步 %4 个快照（%5 次切换），"
                   "未同步丢弃 %6")
                .arg(summary.sample_count[0])
                .arg(summary.sample_count[1])
                .arg(summary.lidar_imu_sample_count)
                .arg(summary.time_sync_sample_count)
                .arg(summary.time_sync_transition_count)
                .arg(summary.unsyncedDropCount()));
      } else {
        imu_record_status_label_->setText(
            uiText("Saved: onboard IMU %1/%2, images %3x4, LiDAR %4 "
                   "batches + %5 IMU samples, time sync %6 snapshots (%7 switches), "
                   "dropped sets %8, unsynced dropped %9",
                   "已保存：板载 IMU %1/%2，图像 %3×4，雷达 %4 批点云 + "
                   "%5 个 IMU 样本，"
                   "时间同步 %6 个快照（%7 次切换），丢弃帧集 %8，"
                   "未同步丢弃 %9")
                .arg(summary.sample_count[0])
                .arg(summary.sample_count[1])
                .arg(*std::min_element(summary.image_count.begin(),
                                       summary.image_count.end()))
                .arg(summary.lidar_batch_count)
                .arg(summary.lidar_imu_sample_count)
                .arg(summary.time_sync_sample_count)
                .arg(summary.time_sync_transition_count)
                .arg(summary.dropped_frame_sets)
                .arg(summary.unsyncedDropCount()));
      }
      imu_record_status_label_->setStyleSheet(QStringLiteral(
          "background: #eff8ff; color: #175cd3; border: 1px solid #b2ddff;"
          "border-radius: 5px; padding: 4px 8px; font-weight: 600;"));
      appendLog(QStringLiteral(
                    "Dataset saved: mode=%1 root=%2 imu0=%3 imu1=%4 "
                    "camera_images=%5/%6/%7/%8 dropped_sets=%9 "
                    "lidar_batches=%10 lidar_points=%11 "
                    "dropped_lidar_batches=%12 dropped_lidar_points=%13 "
                    "lidar_imu_samples=%14 unsynced_drops="
                    "imu0:%15/imu1:%16 camera:%17 lidar:%18/%19 "
                    "lidar_imu:%20 "
                    "time_sync=%21 transitions=%22")
                    .arg(summary.mode == DatasetRecordingMode::ImuOnly
                             ? QStringLiteral("imu-only")
                             : QStringLiteral("full"))
                    .arg(recorded_dataset_root_)
                    .arg(summary.sample_count[0])
                    .arg(summary.sample_count[1])
                    .arg(summary.image_count[0])
                    .arg(summary.image_count[1])
                    .arg(summary.image_count[2])
                    .arg(summary.image_count[3])
                    .arg(summary.dropped_frame_sets)
                    .arg(summary.lidar_batch_count)
                    .arg(summary.lidar_point_count)
                    .arg(summary.dropped_lidar_batches)
                    .arg(summary.dropped_lidar_points)
                    .arg(summary.lidar_imu_sample_count)
                    .arg(summary.unsynced_imu_samples_dropped[0])
                    .arg(summary.unsynced_imu_samples_dropped[1])
                    .arg(summary.unsynced_camera_frame_sets_dropped)
                    .arg(summary.unsynced_lidar_batches_dropped)
                    .arg(summary.unsynced_lidar_points_dropped)
                    .arg(summary.unsynced_lidar_imu_samples_dropped)
                    .arg(summary.time_sync_sample_count)
                    .arg(summary.time_sync_transition_count));
      appendLog(QStringLiteral(
                    "Raw RTCM saved: rover=%1 batches/%2 bytes, "
                    "Agent dropped=%3 bytes; base=%4 batches/%5 bytes")
                    .arg(summary.rover_rtcm_batch_count)
                    .arg(summary.rover_rtcm_byte_count)
                    .arg(summary.rover_rtcm_agent_dropped_bytes)
                    .arg(summary.base_rtcm_batch_count)
                    .arg(summary.base_rtcm_byte_count));
      loadRecordedDataset(recorded_dataset_root_, false);
    } else {
      imu_record_status_label_->setText(
          uiText("Recording save failed", "录制保存失败"));
      imu_record_status_label_->setStyleSheet(QStringLiteral(
          "background: #fef3f2; color: #b42318; border: 1px solid #fecdca;"
          "border-radius: 5px; padding: 4px 8px; font-weight: 700;"));
      const QString error = toQString(summary.error);
      appendLog(QStringLiteral("Dataset recording save failed: %1").arg(error));
      QMessageBox::critical(
          this, uiText("Dataset recording failed", "数据集录制失败"), error);
    }
    const auto lossWarning=summary.camera_loss.warning();
    if(!lossWarning.isEmpty()){
      showRecordingLossWarning(imu_record_status_label_->text(),lossWarning);
      appendLog(uiText("Recording ended with image loss: ","录制结束，存在丢帧： ")+lossWarning);
    }
    refreshControls();
  }

  void startSystemUpgrade() {
    if (worker_running_ || wifi_operation_running_ ||
        camera_exposure_operation_running_ || cors_session_.active() ||
        camera_encoding_operation_running_ || !client_.isOpen()) {
      if (!client_.isOpen()) {
        showOpenDeviceHint(uiText("system upgrade", "系统升级"));
      }
      return;
    }
    operation_controller_.join();
    const QString path = QFileDialog::getOpenFileName(
        this,
        uiText("Select Prism system update package", "选择 Prism 系统升级包"),
        QString(),
        uiText("Prism system update (*.zip)",
               "Prism 系统升级包 (*.zip)"),
        nullptr, QFileDialog::DontUseNativeDialog);
    if (path.isEmpty()) return;

    prism::SystemUpgradePackageInfo package;
    try {
      package =
          prism_runtime::inspectSystemUpgradePackage(path.toStdString());
      if (package.agent_version != PRISM_REQUIRED_USB_SDK_VERSION) {
        QMessageBox::warning(
            this, uiText("Agent version mismatch", "Agent 版本不匹配"),
            uiText("This package targets Agent %1. Select an Agent %2 package.",
                   "此升级包的 Agent 版本为 %1，请选择 Agent %2 的升级包。")
                .arg(toQString(package.agent_version), QStringLiteral(PRISM_REQUIRED_USB_SDK_VERSION)));
        return;
      }
    } catch (const std::exception& ex) {
      QMessageBox::critical(
          this, uiText("Invalid system update package", "系统升级包无效"),
          uiText("The selected ZIP must contain a matching agent image and "
                 "sensor-board BOOT.BIN.\n\n%1",
                 "所选 ZIP 必须同时包含匹配的 agent 镜像和 sensor-board "
                 "BOOT.BIN。\n\n%1")
              .arg(ex.what()));
      return;
    }

    if (QMessageBox::warning(
            this,
            uiText("Upgrade Prism system", "升级 Prism 系统"),
            (package.format_version == 3
              ? uiText("Stop capture before updating. Keep power connected throughout. When success is confirmed, restart the device once to apply all changes."
                       "\n\nPackage: %1\nAgent: %2\nSensor Board: %3\n\nContinue?",
                       "请先停止采集并保持供电。确认升级成功后，整机重启一次即可生效。"
                       "\n\n升级包：%1\nAgent：%2\nSensor Board：%3\n\n是否继续？")
              : package.format_version == 2
              ? uiText("Stop all capture first. This full package updates Agent, Sensor Board, Web and the network service. The connection will disconnect and reconnect automatically. Application failures roll back Linux files; Sensor Board firmware is not rolled back with them. RTK is not checked or controlled."
                       "\n\nPackage: %1\nAgent: %2\nsensor-board: %3\n\nContinue?",
                       "请先停止所有采集。此完整包将更新Agent、Sensor Board、Web和网络服务；期间连接会断开并自动重连。应用安装失败会回退Linux文件，Sensor Board固件不随之回退。不检查或控制RTK。"
                       "\n\n升级包：%1\nAgent：%2\nsensor-board：%3\n\n是否继续？")
              : uiText("Camera and IMU streams must be stopped. This package will "
                   "validate both images. If the sensor-board version is "
                   "unchanged, its update is skipped; otherwise it is upgraded "
                   "and restarted after QSPI read-back verification. The agent "
                   "is upgraded last. RTK is not checked or controlled; RTK stop is not confirmed."
                   "\n\nPackage: %1\nAgent: %2\nsensor-board: %3\n\nContinue?",
                   "必须先停止相机和 IMU 数据流。系统会校验两个固件；"
                   "Sensor Board 版本相同时跳过刷写，否则先升级 Sensor Board，"
                   "并在 QSPI 回读验证成功后重启。最后更新 Agent。升级不检查或控制RTK，RTK停止状态未确认。"
                   "\n\n升级包：%1\nAgent：%2\nsensor-board：%3\n\n是否继续？"))
                .arg(toQString(package.package_version))
                .arg(toQString(package.agent_version))
                .arg(toQString(package.sensor_board_version)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
      return;
    }

    worker_running_ = true;
    upgrade_running_ = true;
    stop_requested_ = false;
    setRunningUi(true);
    stop_button_->setEnabled(false);
    updateStatus(uiText("Validating Prism system update package",
                        "正在验证 Prism 系统升级包"));
    appendLog(
        QStringLiteral("System update package: %1 | package=%2 agent=%3 "
                       "sensor-board=%4")
            .arg(path)
            .arg(toQString(package.package_version))
            .arg(toQString(package.agent_version))
            .arg(toQString(package.sensor_board_version)));
      operation_controller_.start([this, path]() {
      try {
        const auto hello = client_.hello();
        appendLog(QStringLiteral("Connected to %1 %2")
                      .arg(toQString(hello.app)).arg(toQString(hello.version)));
        prism::UpgradeOptions options;
        const auto result = client_.upgradeSystem(
            path.toStdString(), options,
            [this](const prism::SystemUpgradeProgress& status) {
              const unsigned percent = status.total_bytes == 0
                                           ? 0U
                                           : static_cast<unsigned>(
                                                 (status.completed_bytes * 100U) /
                                                 status.total_bytes);
              const QString phase =
                  status.phase == prism::SystemUpgradePhase::Agent
                      ? QStringLiteral("agent")
                      : (status.phase ==
                                 prism::SystemUpgradePhase::SensorBoard
                             ? QStringLiteral("sensor-board")
                             : (status.phase ==
                                        prism::SystemUpgradePhase::Complete
                                    ? QStringLiteral("complete")
                                    : QStringLiteral("validating")));
              updateStatus(QStringLiteral("System upgrade %1% [%2]: %3")
                               .arg(percent)
                               .arg(phase)
                               .arg(toQString(status.message)));
              appendLog(QStringLiteral(
                            "System upgrade phase=%1 component=%2/%3 "
                            "overall=%4/%5: %6")
                            .arg(phase)
                            .arg(status.component_received)
                            .arg(status.component_total)
                            .arg(status.completed_bytes)
                            .arg(status.total_bytes)
                            .arg(toQString(status.message)));
            });
        const bool sensor_board_skipped = result.sensor_board.state ==
            prism::SensorBoardUpgradeStatus::SkippedSameVersion;
        updateStatus(result.package.format_version == 3
            ? uiText("Complete update verified. Restart the device once to apply all changes.",
                     "完整升级已验证完成，整机重启一次即可生效。")
            : result.package.format_version == 2
            ? uiText("Agent, Sensor Board, Web and network service updated and verified",
                     "Agent、Sensor Board、Web和网络服务均已更新并验证")
            : sensor_board_skipped
            ? uiText("Agent updated; Sensor Board skipped (same version)",
                     "Agent 更新完成；Sensor Board 版本相同，已跳过")
            : uiText("Prism system upgrade complete", "Prism 系统升级完成"));
        appendLog(toQString(result.sensor_board.message));
        appendLog(
            QStringLiteral("System upgrade committed: package=%1 agent=%2 "
                           "sensor-board=%3")
                .arg(toQString(result.package.package_version))
                .arg(toQString(result.agent.installed_version))
                .arg(toQString(result.package.sensor_board_version)));
        client_.closeDevice();
        appendLog(QStringLiteral("Device connection closed after system upgrade"));
      } catch (const std::exception& ex) {
        updateStatus(uiText("System upgrade failed: %1",
                            "系统升级失败：%1")
                         .arg(ex.what()));
        appendLog(
            QStringLiteral("System upgrade error: %1").arg(ex.what()));
        client_.closeDevice();
      }
      upgrade_running_ = false;
      worker_running_ = false;
      post([this]() {
        refreshControls();
      });
    });
  }

  void stopWorker() {
    stop_requested_ = true;
    if(auto raw=rawRecording())raw->finish();
    operation_controller_.join();
  }

  void resetUi() {
    start_time_ = std::chrono::steady_clock::now();
    camera_preview_generation_.fetch_add(1, std::memory_order_acq_rel);
    independent_preview_mailbox_.reset(camera_preview_generation_.load(std::memory_order_acquire));
    resetGroupedPreview(camera_preview_generation_.load(std::memory_order_acquire));
    {
      std::lock_guard<std::mutex> lock(camera_preview_mutex_);
      camera_preview_jobs_.clear();
      camera_preview_completed_.clear();
      camera_preview_next_sequence_ = 1;
    }
    camera_frames_.fill(0);
    camera_lane_progress_.reset();
    camera_missing_notice_.fill(false);
    profile_preview_rendered_.fill(0);
    profile_preview_first_ms_.fill(0);
    profile_preview_last_ms_.fill(0);
    profile_preview_max_gap_ms_.fill(0);
    profile_preview_latest_sequence_.fill(0);
    profile_preview_fault_.fill(QString());
    for(auto& fps:profile_measured_millifps_)fps.store(0);
    camera_frame_sets_ = 0;
    latest_camera_images_.fill(QImage());
    latest_camera_full_resolution_.fill(false);
    live_camera_zoom_dialog_->setImageSet(latest_camera_images_,
        live_camera_zoom_dialog_->selectedCamera(), QString(),
        latest_camera_full_resolution_);
    latest_camera_frame_id_ = 0;
    imu_samples_.fill(0);
    imu_fsync_events_.fill(0);
    imu_timestamp_alarm_.fill(false);
    imu_timestamp_alarm_detail_.fill(QString());
    {
      std::lock_guard<std::mutex> lock(imu_ui_mutex_);
      pending_imu_ui_ = {};
      pending_imu_ui_dirty_.fill(false);
      for (auto& samples : pending_imu_plot_samples_) samples.clear();
    }
    latest_device_info_valid_ = false;
    latest_gnss_timing_status_.reset();
    latest_rk_heartbeat_time_us_ = 0;
    if (imu_alarm_label_ != nullptr) {
      imu_alarm_label_->setText(
          uiText("Timestamp interval: OK", "时间戳间隔：正常"));
      imu_alarm_label_->setStyleSheet(QStringLiteral(
          "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
          "border-radius: 5px; padding: 4px 8px; font-weight: 600;"));
    }
    if (time_sync_label_ != nullptr) {
      time_sync_label_->setText(
          uiText("Time sync: waiting for DeviceInfo", "时间同步：等待 DeviceInfo"));
      time_sync_label_->setStyleSheet(QStringLiteral(
          "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
          "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
      time_sync_label_->setToolTip(QString());
    }
    if (host_time_sync_label_ != nullptr) {
      host_time_sync_label_->setText(
          uiText("Host/device clock: not measured",
                 "主机/设备时钟：尚未测量"));
      host_time_sync_label_->setStyleSheet(QStringLiteral(
          "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
          "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
      host_time_sync_label_->setToolTip(QString());
    }
    if (imu_plot_ != nullptr) imu_plot_->clear();
    if (lidar_point_cloud_widget_ != nullptr) {
      lidar_point_cloud_widget_->clearPoints();
    }
    if (lidar_status_label_ != nullptr) {
      lidar_status_label_->setText(
          lidar_enabled_checkbox_->isChecked()
              ? uiText("Waiting to start selected LiDAR",
                       "等待启动所选雷达")
              : uiText("LiDAR disabled", "雷达未启用"));
    }
    for (int i = 0; i < 4; ++i) {
      image_labels_[i]->clearImage(uiText("Waiting", "等待数据"));
      frame_labels_[i]->setStats(
          uiText("RX frame=— fps=0.00 analog gain=—",
                 "接收帧=— 帧率=0.00 模拟增益=—"));
    }
    for (int row = 0; row < 2; ++row) {
      for (int col = 1; col < imu_table_->columnCount(); ++col) {
        imu_table_->item(row, col)->setText(QStringLiteral("-"));
      }
      imu_table_->item(row, 3)->setBackground(QBrush());
      imu_table_->item(row, 3)->setForeground(QBrush());
    }
    meta_text_->clear();
    profile_meta_timer_->stop();
    profile_meta_rows_.fill(QString());
    log_text_->clear();
  }

  void refreshControls() {
    refreshControlsForConnection(client_.isOpen());
  }

  bool offersLidarDiscovery() const {
    // This command was added in Agent 1.4.2. The SDK and board versions
    // do not tell us which commands the connected Agent implements.
    return !maintenance_only_ && latest_device_versions_valid_ &&
           latest_device_versions_.agent == "1.4.2";
  }

  void refreshControlsForConnection(bool connected) {
    if (!connected) latest_device_versions_valid_ = false;
    const bool running = worker_running_;
    const bool time_syncing = time_sync_running_;
    const bool wifi_busy = wifi_operation_running_;
    const bool exposure_busy = camera_exposure_operation_running_;
    const bool encoding_busy = camera_encoding_operation_running_;
    const bool lidar_network_busy = lidar_network_operation_running_;
    const bool busy = running || time_syncing || wifi_busy || exposure_busy ||
                      encoding_busy || lidar_network_busy || device_logs_running_;
    const bool upgrading = upgrade_running_;
    const bool cors_active = cors_session_.active();
    const bool device_open = connected && !maintenance_only_;
    const bool selection_valid = device_selector_->currentIndex() >= 0 &&
        device_selector_->currentIndex() < static_cast<int>(devices_.size());
    device_selector_->setEnabled(!busy && !connected);
    language_selector_->setEnabled(!busy && !connected);
    refresh_devices_button_->setEnabled(!busy && !connected);
    if (camera_page_ != nullptr) camera_page_->setEnabled(device_open);
    if (imu_page_ != nullptr) {
      imu_page_->setEnabled(device_open || hasDatasetImuPlayback());
    }
    if (lidar_page_ != nullptr) {
      lidar_page_->setEnabled(device_open || hasDatasetLidarPlayback());
    }
    if (lidar_enabled_checkbox_ != nullptr) {
      lidar_enabled_checkbox_->setEnabled(device_open && !busy && !upgrading);
    }
    if (lidar_model_selector_ != nullptr) {
      lidar_model_selector_->setEnabled(
          device_open && !busy && !upgrading &&
          lidar_enabled_checkbox_->isChecked());
    }
    const bool lidar_network_controls_enabled =
        device_open && !busy && !upgrading && !cors_active &&
        !client_.streamTransferActive();
    if (!device_open) lidar_communication_enabled_ = true;
    lidar_power_panel_->setAvailable(lidar_network_controls_enabled && lidar_communication_enabled_,
        !device_open || running || client_.streamTransferActive());
    if (lidar_network_enabled_checkbox_ != nullptr) {
      lidar_network_enabled_checkbox_->setEnabled(
          lidar_network_controls_enabled);
    }
    if (lidar_network_host_ip_ != nullptr) {
      lidar_network_host_ip_->setEnabled(lidar_network_controls_enabled);
      lidar_network_netmask_->setEnabled(lidar_network_controls_enabled);
      lidar_network_target_ip_->setEnabled(lidar_network_controls_enabled);
      lidar_network_refresh_button_->setEnabled(
          lidar_network_controls_enabled);
      lidar_network_apply_button_->setEnabled(
          lidar_network_controls_enabled);
      const bool offer_search = device_open && offersLidarDiscovery();
      if (!offer_search && !lidar_network_discover_button_->isHidden()) {
        // Do not leave the prior device's discovery result in the next session.
        lidar_network_status_label_->setText(connected
            ? uiText("Refresh end0 settings", "请刷新 end0 设置")
            : uiText("Open a device to read end0 settings", "打开设备后读取 end0 设置"));
        lidar_network_status_label_->setStyleSheet(QString());
      }
      lidar_network_discover_button_->setVisible(offer_search);
      lidar_network_discover_button_->setEnabled(
          offer_search && lidar_network_controls_enabled && lidar_communication_enabled_);
      lidar_network_probe_button_->setEnabled(
          lidar_network_controls_enabled && lidar_communication_enabled_);
    }
    if (wifi_hotspot_panel_ != nullptr) {
      wifi_hotspot_panel_->setEnabled(device_open);
      wifi_hotspot_panel_->setDeviceOpen(device_open);
      wifi_hotspot_panel_->setControlsLocked(
          running || time_syncing || exposure_busy || encoding_busy ||
          upgrading || cors_active || lidar_network_busy ||
          client_.streamTransferActive());
    }
    if (cors_panel_ != nullptr) {
      cors_panel_->setEnabled(device_open);
      cors_panel_->setDeviceOpen(device_open);
      cors_panel_->setTimeSyncLocked(busy || upgrading || cors_active || !device_open || client_.streamTransferActive());
      cors_panel_->setControlsLocked(
          time_syncing || wifi_busy || exposure_busy || encoding_busy ||
          lidar_network_busy || upgrading);
    }
    if (device_info_panel_ != nullptr) {
      device_info_panel_->setDeviceOpen(connected);
      device_info_panel_->setControlsLocked(
          maintenance_only_ || busy || upgrading || cors_active ||
          client_.streamTransferActive());
    }
    if (camera_exposure_panel_ != nullptr) {
      camera_exposure_panel_->setDeviceOpen(device_open);
      camera_exposure_panel_->setCaptureActive(running && !upgrading);
      camera_exposure_panel_->setControlsLocked(
          time_syncing || wifi_busy || encoding_busy || upgrading || lidar_network_busy);
    }
    if(native_camera_control_panel_ != nullptr) {
      native_camera_control_panel_->setAvailability(device_open&&native_control_available_,running && !upgrading,
          time_syncing || wifi_busy || encoding_busy || upgrading || lidar_network_busy);
    }
    if(mixed_exposure_panel_)mixed_exposure_panel_->setAvailability(device_open&&
      !(time_syncing||wifi_busy||encoding_busy||upgrading||lidar_network_busy));
    if (camera_encoding_panel_ != nullptr) {
      camera_encoding_panel_->setDeviceOpen(device_open);
      camera_encoding_panel_->setCaptureActive(
          running || client_.streamTransferActive());
      camera_encoding_panel_->setControlsLocked(
          time_syncing || wifi_busy || exposure_busy || upgrading ||
          cors_active || lidar_network_busy);
    }
    const bool imu_available = device_open || hasDatasetImuPlayback();
    if (imu0_selector_ != nullptr) imu0_selector_->setEnabled(imu_available);
    if (imu1_selector_ != nullptr) imu1_selector_->setEnabled(imu_available);
    open_device_button_->setEnabled(!busy && !connected && selection_valid);
    open_network_button_->setEnabled(!busy && !connected);
    close_device_button_->setEnabled(
        connected && !upgrading && !time_syncing && !wifi_busy &&
        !exposure_busy && !encoding_busy);
    start_button_->setEnabled(!busy && device_open);
    stop_button_->setEnabled(running);
    const bool gps_time_authoritative = gpsTimeIsAuthoritative();
    host_time_sync_button_->setEnabled(
        !busy && device_open && !cors_active &&
        !client_.streamTransferActive() && !gps_time_authoritative);
    host_time_sync_button_->setToolTip(
        gps_time_authoritative
            ? uiText("Disabled while external GPS is the authoritative time source",
                     "外部 GPS 作为权威时间源时禁用")
            : QString());
    system_upgrade_button_->setEnabled(
        !busy && connected && !cors_active);
    const bool imu_recording = dataset_recorder_.isActive()||rawRecordingActive();
    refreshRecordingControls(device_open, running);
    if (imu_record_stop_button_ != nullptr) {
      imu_record_stop_button_->setEnabled(imu_recording);
    }
    if (dataset_export_rosbag_button_ != nullptr) {
      dataset_export_rosbag_button_->setEnabled(
          !loaded_dataset_root_.isEmpty() && !dataset_metadata_only_ && !dataset_raw8_ && !imu_recording &&
          !worker_running_ && !rosbag_export_running_);
    }
    if (dataset_validate_button_ != nullptr) {
      if (dataset_export_images_button_ != nullptr) {
        const bool can_export=!loaded_dataset_root_.isEmpty()&&!imu_recording&&!worker_running_&&!rosbag_export_running_;
        dataset_export_images_button_->setEnabled(can_export);
        dataset_export_common_action_->setEnabled(can_export);
        dataset_export_images_action_->setEnabled(can_export&&dataset_image_export_available_);
        dataset_export_png_action_->setEnabled(can_export&&dataset_image_export_available_);
      }
      dataset_validate_button_->setEnabled(
          !dataset_recorder_.isActive() && !worker_running_ &&
          !rosbag_export_running_);
    }
    if (dataset_playback_button_ != nullptr) {
      updateDatasetPlaybackControls();
    }
  }

  void setRunningUi(bool running) {
    refreshControls();
    status_label_->setText(
        running ? uiText("Running", "正在运行")
                : (client_.isOpen() ? uiText("Device open", "设备已打开")
                                    : uiText("Device closed", "设备已关闭")));
  }

  void post(const std::function<void()>& fn) {
    QMetaObject::invokeMethod(this, fn, Qt::QueuedConnection);
  }

  void appendLog(const QString& text) {
    if(profilePreviewEnabled())
      std::cerr<<"PROFILE_VIEWER "<<text.toStdString()<<std::endl;
    post([this, text]() {
      appendLogLine(
          QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz ")) +
          text);
    });
  }

  void appendLogLine(const QString& text) {
    log_text_->appendPlainText(text);
    if (log_auto_scroll_ != nullptr && log_auto_scroll_->isChecked()) {
      auto* scroll_bar = log_text_->verticalScrollBar();
      scroll_bar->setValue(scroll_bar->maximum());
    }
  }

  void updateStatus(const QString& text) {
    post([this, text]() {
      setStatusAppearance(false);
      status_label_->setText(text);
    });
  }

  void updateLidarStatus(const prism::LidarStatus& status) {
    post([this, status]() {
      if (lidar_status_label_ == nullptr) return;
      const QString model = QString::fromLatin1(prism::lidarModelName(status.model));
      QString text;
      QString style;
      if (!status.available) {
        text = uiText("LiDAR backend is unavailable: %1",
                      "LiDAR 后端不可用：%1")
                   .arg(toQString(status.error));
        style = QStringLiteral(
            "background: #fef3f2; color: #b42318; border: 1px solid #fecdca;"
            "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
      } else if (!status.enabled) {
        text = uiText("LiDAR stopped", "雷达已停止");
        style = QStringLiteral(
            "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
            "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
      } else if (!status.connected || !status.receiving) {
        const QString detail = status.error.empty()
                                   ? uiText("waiting for Ethernet data",
                                            "等待以太网数据")
                                   : toQString(status.error);
        text = uiText("%1 enabled; %2", "%1 已启用；%2")
                   .arg(model, detail);
        style = QStringLiteral(
            "background: #fffaeb; color: #b54708; border: 1px solid #fedf89;"
            "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
      } else {
        text = uiText("%1 receiving from %2 | points %3 | dropped %4",
                      "%1 正在接收 %2 | 点数 %3 | 丢弃 %4")
                   .arg(model,
                        status.lidar_ip.empty()
                            ? QStringLiteral("-")
                            : toQString(status.lidar_ip))
                   .arg(status.point_count)
                   .arg(status.dropped_point_count);
        style = QStringLiteral(
            "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
            "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
      }
      lidar_status_label_->setText(text);
      lidar_status_label_->setStyleSheet(style);
    });
  }

  void updateLidarNetworkStatus(const prism::LidarNetworkStatus& status,
                                LidarNetworkOperation operation) {
    post([this, status, operation]() {
      if (lidar_network_status_label_ == nullptr) return;
      lidar_communication_enabled_ = status.configuration.enabled;
      {
        const QSignalBlocker blocker(lidar_network_enabled_checkbox_);
        lidar_network_enabled_checkbox_->setChecked(
            status.configuration.enabled);
      }
      lidar_network_host_ip_->setText(
          toQString(status.configuration.host_ip));
      lidar_network_netmask_->setText(
          toQString(status.configuration.netmask));
      lidar_network_target_ip_->setText(
          toQString(status.configuration.lidar_ip));

      QString text;
      QString style;
      if (!status.configuration.enabled && status.error_code == 0) {
        const auto port = status.interface_present && status.link_up
            ? uiText("%1 enabled", "%1 已启用")
            : uiText("%1 unavailable", "%1 不可用");
        text = uiText("LiDAR communication off | %1", "雷达通信已关闭 | %1")
                   .arg(port.arg(toQString(status.interface_name)));
        style = QStringLiteral(
            "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
            "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
      } else if (!status.interface_present || !status.link_up ||
                 !status.address_applied || !status.same_subnet ||
                 status.error_code != 0) {
        const QString detail = status.error.empty()
                                   ? uiText("configuration is not active",
                                            "配置尚未生效")
                                   : toQString(status.error);
        text = uiText(
                   "%1 %2/%3 -> Mid360 %4 | %5",
                   "%1 %2/%3 -> Mid360 %4 | %5")
                   .arg(toQString(status.interface_name),
                        toQString(status.configuration.host_ip),
                        toQString(status.configuration.netmask),
                        toQString(status.configuration.lidar_ip), detail);
        style = QStringLiteral(
            "background: #fef3f2; color: #b42318; border: 1px solid #fecdca;"
            "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
      } else {
        text = prism_viewer::ui::lidarNetworkSummary(status, operation);
        style = status.target_reachable && operation != LidarNetworkOperation::Save
            ? QStringLiteral(
                  "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
                  "border-radius: 6px; padding: 7px 10px; font-weight: 600;")
            : QStringLiteral(
                  "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
                  "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
      }
      lidar_network_status_label_->setText(text);
      lidar_network_status_label_->setStyleSheet(style);
      refreshControls();
    });
  }

  void startLidarPowerOperation(prism::LidarModel model,int action,bool speed=false) {
    if(!client_.isOpen() || worker_running_ || time_sync_running_ || wifi_operation_running_ ||
       camera_exposure_operation_running_ || camera_encoding_operation_running_ ||
       cors_session_.active() || lidar_network_operation_running_ || upgrade_running_ || client_.streamTransferActive())return;
    if(action && QMessageBox::question(this,uiText("LiDAR hardware state","雷达硬件状态"),
        speed?uiText("Change LiDAR motor speed? Device readback will be checked.","确认切换雷达转速？切换后将读取设备确认。"):
        action==2?uiText("Put the LiDAR into hardware standby?","确认让雷达进入硬件待机？"):
        uiText("Wake the LiDAR? Motor startup can take more than ten seconds.","确认唤醒雷达？电机启动可能需要十余秒。"),
        QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
    operation_controller_.join();lidar_network_operation_running_=true;
    lidar_power_panel_->setBusy(true);refreshControls();
    operation_controller_.start([this,model,action,speed]{
      try {
        if(speed){
          auto state=withClientIo([&]{return action?client_.setLidarSpeedMode(model,static_cast<prism::LidarSpeedMode>(action),5000):client_.lidarSpeedStatus(model,3000);});
          post([this,state]{lidar_network_operation_running_=false;lidar_power_panel_->setBusy(false);lidar_power_panel_->setSpeedResult(state);refreshControls();});
          return;
        }
        auto state=withClientIo([&]{return action?client_.setLidarStandby(model,action==2,15000):client_.lidarPowerStatus(model,3000);});
        post([this,state]{lidar_network_operation_running_=false;lidar_power_panel_->setBusy(false);lidar_power_panel_->setResult(state);refreshControls();});
      } catch(const std::exception& e) {
        const QString error=toQString(e.what());
        post([this,error]{lidar_network_operation_running_=false;lidar_power_panel_->setBusy(false);lidar_power_panel_->setError(error);refreshControls();});
      }
    });
  }

  void startLidarNetworkOperation(LidarNetworkOperation operation) {
    if (operation == LidarNetworkOperation::Discover &&
        (!offersLidarDiscovery() || !lidar_communication_enabled_)) {
      return;
    }
    if (!client_.isOpen()) {
      showOpenDeviceHint(QStringLiteral("LiDAR"));
      return;
    }
    if (worker_running_ || time_sync_running_ || wifi_operation_running_ ||
        camera_exposure_operation_running_ ||
        camera_encoding_operation_running_ || cors_session_.active() ||
        lidar_network_operation_running_ || upgrade_running_ ||
        client_.streamTransferActive()) {
      QMessageBox::warning(
          this, uiText("LiDAR network controls unavailable",
                       "LiDAR 网络控制不可用"),
          uiText("Stop camera, IMU, and LiDAR transfer and wait for the "
                 "current device operation to finish.",
                 "请停止相机、IMU 和 LiDAR 传输，并等待当前设备操作完成。"));
      return;
    }
    prism::LidarNetworkConfiguration configuration;
    if (lidar_power_panel_) lidar_power_panel_->clear();
    configuration.enabled = lidar_network_enabled_checkbox_->isChecked();
    configuration.host_ip = lidar_network_host_ip_->text().trimmed().toStdString();
    configuration.netmask = lidar_network_netmask_->text().trimmed().toStdString();
    configuration.lidar_ip =
        lidar_network_target_ip_->text().trimmed().toStdString();

    operation_controller_.join();
    lidar_network_operation_running_ = true;
    lidar_network_status_label_->setStyleSheet(QString());
    lidar_network_status_label_->setText(
        operation == LidarNetworkOperation::Discover
            ? uiText("Searching for Livox devices on end0...", "正在通过 end0 搜索 Livox 雷达……")
            : operation == LidarNetworkOperation::Read
            ? uiText("Reading end0 settings...", "正在读取 end0 设置……")
            : (operation == LidarNetworkOperation::Save
                   ? uiText("Saving and applying end0 settings...",
                            "正在保存并应用 end0 设置……")
                   : uiText("Testing Mid360 connection...",
                            "正在测试 Mid360 连接……")));
    refreshControls();
    operation_controller_.start([this, operation, configuration]() {
      try {
        if (operation == LidarNetworkOperation::Discover) {
          const auto result = withClientIo([this] { return client_.discoverLidars(); });
          post([this, result]() {
            prism_viewer::ui::chooseLidarAddress(
                this, result, *lidar_network_target_ip_, *lidar_network_status_label_,
                [this] { return client_.isOpen() && offersLidarDiscovery(); });
            lidar_network_operation_running_ = false;
            refreshControls();
          });
          return;
        }
        const prism::LidarNetworkStatus status =
            operation == LidarNetworkOperation::Read
                ? client_.lidarNetworkStatus()
                : (operation == LidarNetworkOperation::Save
                       ? client_.saveLidarNetworkConfiguration(configuration)
                       : client_.probeLidarNetwork());
        post([this, status, operation]() {
          lidar_network_operation_running_ = false;
          updateLidarNetworkStatus(status, operation);
          appendLogLine(
              QDateTime::currentDateTime().toString(
                  QStringLiteral("HH:mm:ss.zzz ")) +
              QStringLiteral(
                  "LiDAR network operation=%1 interface=%2 host=%3 mask=%4 "
                  "target=%5 link=%6 applied=%7 reachable=%8 persisted=%9 error=%10")
                  .arg(static_cast<int>(operation))
                  .arg(toQString(status.interface_name))
                  .arg(toQString(status.configuration.host_ip))
                  .arg(toQString(status.configuration.netmask))
                  .arg(toQString(status.configuration.lidar_ip))
                  .arg(status.link_up ? 1 : 0)
                  .arg(status.address_applied ? 1 : 0)
                  .arg(status.target_reachable ? 1 : 0)
                  .arg(status.persisted ? 1 : 0)
                  .arg(status.error_code));
          refreshControls();
        });
      } catch (const std::exception& exception) {
        const QString error = toQString(exception.what());
        post([this, error, operation]() {
          lidar_network_operation_running_ = false;
          lidar_network_status_label_->setText(
              operation == LidarNetworkOperation::Discover
                  ? prism_viewer::ui::lidarDiscoveryErrorText(error)
                  : uiText("LiDAR network operation failed: %1",
                           "LiDAR 网络操作失败：%1").arg(error));
          lidar_network_status_label_->setStyleSheet(QStringLiteral(
              "background: #fef3f2; color: #b42318; border: 1px solid #fecdca;"
              "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
          appendLogLine(
              QDateTime::currentDateTime().toString(
                  QStringLiteral("HH:mm:ss.zzz ")) +
              QStringLiteral("LiDAR network operation failed: %1").arg(error));
          refreshControls();
        });
      }
    });
  }

  void queueLidarPreview(std::vector<prism::LidarPoint> points,
                         prism::LidarModel model, uint64_t total_points,
                         uint32_t batch_id, bool timestamp_synced) {
    if (!lidar_ui_enabled_.load(std::memory_order_acquire)) return;
    post([this, points = std::move(points), model, total_points, batch_id,
          timestamp_synced]() {
      if (lidar_point_cloud_widget_ == nullptr) return;
      lidar_point_cloud_widget_->appendPoints(points);
      const QString model_name = QString::fromLatin1(prism::lidarModelName(model));
      const QString status =
          uiText("%1 point cloud | received %2 | batch %3 | displayed %4",
                 "%1 点云 | 已接收 %2 | 批次 %3 | 显示 %4")
              .arg(model_name)
              .arg(total_points)
              .arg(batch_id)
              .arg(lidar_point_cloud_widget_->pointCount());
      lidar_status_label_->setText(
          timestamp_synced
              ? status + uiText(" | RK time synced", " | RK 时间已同步")
              : status +
                    uiText(" | time unsynced: preview only; recording waits "
                           "for synchronized device time",
                           " | 时间未同步：仅预览；录制等待有效的设备同步时间"));
      lidar_status_label_->setStyleSheet(
          timestamp_synced
              ? QStringLiteral(
                    "background: #ecfdf3; color: #027a48; border: 1px solid "
                    "#abefc6; border-radius: 6px; padding: 7px 10px; "
                    "font-weight: 600;")
              : QStringLiteral(
                    "background: #fffaeb; color: #b54708; border: 1px solid "
                    "#fedf89; border-radius: 6px; padding: 7px 10px; "
                    "font-weight: 600;"));
    });
  }

  void renderDeviceInfoStatus() {
    if (!latest_device_info_valid_) return;
    const auto& info = latest_device_info_;
    const bool external_time_synced =
        latest_gnss_timing_status_.has_value() &&
        latest_gnss_timing_status_->time_synced;
    auto imu_text = [&info](size_t sensor) {
      const uint8_t bit = static_cast<uint8_t>(1u << sensor);
      if ((info.imu_present_mask & bit) == 0u)
        return uiText("not seen", "未检测到");
      if ((info.imu_time_synced_mask & bit) != 0u)
        return uiText("synced", "已同步");
      if ((info.imu_receiving_mask & bit) != 0u)
        return uiText("unsynced", "未同步");
      return uiText("idle", "空闲");
    };
    QString rk_time = uiText("RK time waiting for heartbeat",
                             "等待心跳中的 RK 时间");
    if (latest_rk_heartbeat_time_us_ != 0u) {
      rk_time = QDateTime::fromMSecsSinceEpoch(
                    static_cast<qint64>(
                        latest_rk_heartbeat_time_us_ / 1000u))
                    .toUTC()
                    .toString(
                        QStringLiteral("yyyy-MM-dd HH:mm:ss 'UTC'"));
    }
    QString text;
    QString style;
    if (info.sensor_board_error_flags != 0u) {
      const QString detail =
          info.sensor_board_error.empty()
              ? QString::fromLatin1(prism_runtime::sensorBoardErrorCodeName(
                    info.sensor_board_error_code))
              : toQString(info.sensor_board_error);
      text = uiText(
                 "sensor-board transfer error: %1 | flags=0x%2 | RK %3",
                 "sensor-board 传输错误：%1 | 标志=0x%2 | RK %3")
                 .arg(detail)
                 .arg(info.sensor_board_error_flags, 8, 16,
                      QLatin1Char('0'))
                 .arg(rk_time);
      style = QStringLiteral(
          "background: #fef3f2; color: #b42318; border: 1px solid #fecdca;"
          "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
    } else if (!info.sensor_board_online) {
      text = uiText("Time sync: sensor-board offline | RK %1 | "
                    "IMU0 %2 | IMU1 %3",
                    "时间同步：sensor-board 离线 | RK %1 | "
                    "IMU0 %2 | IMU1 %3")
                 .arg(rk_time, imu_text(0), imu_text(1));
      style = QStringLiteral(
          "background: #fef3f2; color: #b42318; border: 1px solid #fecdca;"
          "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
    } else if (!info.sensor_board_time_synced) {
      text = uiText("Time sync: UNSYNCED | RK %1 | "
                    "waiting for an external time source | IMU0 %2 | IMU1 %3",
                    "时间同步：未同步 | RK %1 | "
                    "等待外部时间源 | IMU0 %2 | IMU1 %3")
                 .arg(rk_time, imu_text(0), imu_text(1));
      style = QStringLiteral(
          "background: #fffaeb; color: #b54708; border: 1px solid #fedf89;"
          "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
    } else if (!external_time_synced) {
      text = uiText("Time source: Internal time | Sensor time: SYNCED | external time: NOT SYNCED | "
                    "RK %1 | IMU0 %2 | IMU1 %3",
                    "时间来源：内部时间 | 传感器时间：已同步 | 外部授时：未同步 | "
                    "RK %1 | IMU0 %2 | IMU1 %3")
                 .arg(rk_time, imu_text(0), imu_text(1));
      style = QStringLiteral(
          "background: #fffaeb; color: #b54708; border: 1px solid #fedf89;"
          "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
    } else {
      text = uiText("Time source: External time | Sensor time: SYNCED | external time: SYNCED | "
                    "RK %1 | IMU0 %2 | IMU1 %3",
                    "时间来源：外部时间 | 传感器时间：已同步 | 外部授时：已同步 | "
                    "RK %1 | IMU0 %2 | IMU1 %3")
                 .arg(rk_time, imu_text(0), imu_text(1));
      style = QStringLiteral(
          "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
          "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
    }
    time_sync_label_->setText(text);
    time_sync_label_->setStyleSheet(style);
    time_sync_label_->setToolTip(
        QStringLiteral(
            "DeviceInfo: product=%1 USB=%2 IMUs=%3 mask=0x%4 "
            "cameras=%5 mask=0x%6 IMU-fps=%7 camera-fps=%8 "
            "sensor-board-error=0x%9")
            .arg(toQString(info.product_serial))
            .arg(QString::fromLatin1(
                prism_runtime::usbLinkSpeedName(info.usb_speed)))
            .arg(info.detected_imu_count)
            .arg(info.imu_present_mask, 2, 16, QLatin1Char('0'))
            .arg(info.detected_camera_count)
            .arg(info.camera_present_mask, 2, 16, QLatin1Char('0'))
            .arg(info.imu_fps)
            .arg(info.camera_fps)
            .arg(info.sensor_board_error_flags, 8, 16,
                 QLatin1Char('0')));
  }

  void updateDeviceInfo(const prism::DeviceInfo& info,
                        TimeSyncProvider time_sync_provider) {
    const auto observed_at = std::chrono::steady_clock::now();
    auto effective_info = info;
    if (effective_info.device_model == prism::DeviceModel::Unknown)
      effective_info.device_model = capture_model_.load() == prism::DeviceModel::Prism413GSV0Mono
          ? prism::DeviceModel::Prism413GSV0Mono : prism::DeviceModel::Prism413GSV0;
    post([this, info = effective_info, time_sync_provider, observed_at]() {
      recording_usb_gate_.observe(info.usb_speed, observed_at);
      enforceRecordingUsbLink();
      latest_device_info_ = info;
      if (camera_exposure_panel_ != nullptr)
        camera_exposure_panel_->setDeviceModel(info.device_model);
      latest_time_sync_provider_ = time_sync_provider;
      latest_device_info_valid_ = true;
      dataset_recorder_.appendTimeSync(
          info, time_sync_provider, latest_rk_heartbeat_time_us_);
      if (device_info_panel_ != nullptr) {
        device_info_panel_->setInfo(info, time_sync_provider);
      }
      renderDeviceInfoStatus();
      refreshControls();
    });
  }

  // Open and manual refresh run on the UI thread. A queued version update
  // could otherwise restore the preceding device's capabilities after close.
  void updateDeviceVersions(const prism::DeviceVersions& versions) {
    latest_device_versions_ = versions;
    latest_device_versions_valid_ = true;
    if (device_info_panel_ != nullptr) device_info_panel_->setVersions(versions);
  }

  // Call with client I/O ownership. Optional diagnostics must never cause the
  // existing timing query, opening a device, or starting capture to fail.
  void queryGnssReceptionStatus() {
    if (!gnss_reception_query_supported_.load(std::memory_order_acquire)) return;
    try {
      const auto status = client_.gnssReceptionStatus();
      post([this, status]() {
        if (cors_panel_) cors_panel_->setGnssReceptionStatus(status);
      });
    } catch (const std::exception& error) {
      gnss_reception_query_supported_.store(false, std::memory_order_release);
      post([this]() {
        if (cors_panel_) cors_panel_->setGnssReceptionStatus(std::nullopt);
      });
      appendLog(QStringLiteral("GNSS reception diagnostics unavailable; reopen to retry: %1")
                    .arg(QString::fromUtf8(error.what())));
    }
  }

  void queryGnssObservations() {
    const auto now=std::chrono::steady_clock::now();
    if(dataset_recorder_.isActive() && now>=next_gnss_raw_query_) {
      next_gnss_raw_query_=now+std::chrono::milliseconds(50);
      try {
        // Bound work per pass so camera/IMU handling cannot be starved.
        const unsigned query_budget=profilePreviewEnabled()?1:4;
        for(unsigned i=0;i<query_budget;++i) {
          auto raw=client_.gnssRaw(gnss_raw_cursor_,gnss_raw_session_);
          gnss_raw_cursor_=raw.cursor;gnss_raw_session_=raw.session;
          bool more=raw.more;
          dataset_recorder_.appendGnssRaw(std::move(raw),now);
          if(!more) break;
        }
      } catch(const std::exception&) {
        dataset_recorder_.appendGnssRaw({},now,true);
        next_gnss_raw_query_=now+std::chrono::seconds(1);
      }
      if(profilePreviewEnabled())return; // Drain camera credit before another command.
    }
    if(now<next_gnss_observation_query_)return;
    next_gnss_observation_query_=now+std::chrono::milliseconds(100);
    try {
      auto batch=client_.gnssObservations(gnss_observation_cursor_,gnss_observation_session_);
      gnss_observation_cursor_=batch.cursor;gnss_observation_session_=batch.session;
      dataset_recorder_.appendGnss(batch, now);
      post([this,batch=std::move(batch)](){gnss_visualization_->apply(batch);});
    }catch(const std::exception& e){
      dataset_recorder_.appendGnss({}, now, true);
      next_gnss_observation_query_=now+std::chrono::seconds(5);
      QString message=uiText("GNSS graphics unavailable (matching Agent/SDK required): ","GNSS 图形暂不可用（需要匹配的 Agent／SDK）：")+QString::fromUtf8(e.what());
      post([this,message](){gnss_visualization_->unavailable(message);});
    }
  }

  uint64_t gnss_raw_cursor_=0,gnss_raw_session_=0;
  std::chrono::steady_clock::time_point next_gnss_raw_query_{};

  void updateGnssTimingStatus(const prism::GnssTimingStatus& status) {
    post([this, status]() {
      latest_gnss_timing_status_ = status;
      cors_session_.setLiveGga(
          prism_viewer::cors::corsGgaDataFromGnssStatus(status));
      if (cors_panel_ != nullptr) cors_panel_->setGnssTimingStatus(status);
      renderDeviceInfoStatus();
    });
  }

  void updateHeartbeat(const prism::HeartbeatStatus& heartbeat) {
    post([this, heartbeat]() {
      latest_rk_heartbeat_time_us_ = heartbeat.rk_system_time_us;
      if (cors_panel_ != nullptr) {
      }
      renderDeviceInfoStatus();
    });
  }

  void showLiveCameraZoom(int camera) {
    if (camera < 0 || camera >= 4 || latest_camera_images_[camera].isNull()) {
      return;
    }
    live_camera_zoom_camera_.store(camera, std::memory_order_release);
    live_camera_zoom_dialog_->setImageSet(
        latest_camera_images_, camera,
        uiText("Live frame %1", "实时帧 %1").arg(latest_camera_frame_id_),
        latest_camera_full_resolution_);
    live_camera_zoom_dialog_->show();
    live_camera_zoom_dialog_->raise();
    live_camera_zoom_dialog_->activateWindow();
  }

  void showDatasetCameraZoom(int camera) {
    if (camera < 0 || camera >= 4 || dataset_images_[camera].isNull()) return;
    dataset_camera_zoom_dialog_->setImageSet(
        dataset_images_, camera,
        uiText("Dataset frame %1", "数据集帧 %1")
            .arg(dataset_current_frame_ + 1), {true, true, true, true});
    dataset_camera_zoom_dialog_->show();
    dataset_camera_zoom_dialog_->raise();
    dataset_camera_zoom_dialog_->activateWindow();
  }

  QString describeDatasetTimestamp(uint64_t timestamp_us,int timing_mode=-1) const {
    if (dataset_raw8_) {
      if(timing_mode>=0)return prism_viewer::ui::rawTimingDescription(unsigned(timing_mode),timestamp_us,
          uiText("en","zh")==QStringLiteral("zh"));
      return uiText("%1 s (device clock; see per-frame timing)",
          "%1 秒（设备时标；详见各帧时间类型）").arg(double(timestamp_us)/1000000.0,0,'f',6);
    }
    // Unix timestamps in the current product are around 1.7e15 us. Smaller
    // values are monotonic device timestamps and must not be rendered as 1970.
    if (timestamp_us >= 100000000000000ULL) {
      return QDateTime::fromMSecsSinceEpoch(
                 static_cast<qint64>(timestamp_us / 1000ULL))
          .toUTC()
          .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz 'UTC'"));
    }
    return QStringLiteral("%1.%2 s (device monotonic)")
        .arg(timestamp_us / 1000000ULL)
        .arg(timestamp_us % 1000000ULL, 6, 10, QLatin1Char('0'));
  }

  bool hasDatasetImuPlayback() const {
    return !dataset_playback_data_.onboard_imus[0].empty() ||
           !dataset_playback_data_.onboard_imus[1].empty();
  }

  bool hasDatasetLidarPlayback() const {
    return !dataset_playback_data_.lidar_batches.empty() ||
           !dataset_playback_data_.lidar_imu_samples.empty();
  }

  void selectDatasetClock(int tab) {
    const bool independent = dataset_playback_data_.gnss_independent && tab == 3;
    if (independent == dataset_gnss_independent_view_) return;
    setDatasetPlaybackActive(false);
    dataset_gnss_independent_view_ = independent;
    dataset_playback_cursor_ = 0;
    resetDatasetPlaybackVisualization();
    updateDatasetPlaybackControls();
    updateDatasetPlaybackPositionLabel();
  }

  const std::vector<DatasetPlaybackEvent>& activeDatasetTimeline() const {
    return dataset_gnss_independent_view_?dataset_playback_data_.gnss_timeline:dataset_playback_data_.timeline;
  }


  void updateDatasetPlaybackControls() {
    const bool has_frames = dataset_frame_count_ != 0u && !dataset_gnss_independent_view_;
    const bool can_play = !activeDatasetTimeline().empty() &&
                          !worker_running_ && !rosbag_export_running_;
    if (!can_play && dataset_playback_active_) {
      dataset_playback_active_ = false;
      dataset_playback_timer_->stop();
    }
    dataset_previous_frame_button_->setEnabled(
        has_frames && dataset_current_frame_ > 0);
    dataset_next_frame_button_->setEnabled(
        has_frames &&
        static_cast<size_t>(dataset_current_frame_ + 1) <
            dataset_frame_count_);
    dataset_playback_button_->setEnabled(can_play);
    dataset_playback_button_->setText(
        dataset_playback_active_ ? uiText("Pause", "暂停")
                                 : uiText("Play", "播放"));
    dataset_frame_jump_spin_->setEnabled(has_frames);
    dataset_frame_jump_button_->setEnabled(has_frames);
    dataset_frame_slider_->setEnabled(has_frames);
  }

  void updateDatasetPlaybackPositionLabel() {
    if (dataset_playback_position_label_ == nullptr) return;
    const size_t event_count = activeDatasetTimeline().size();
    if (event_count == 0u) {
      dataset_playback_position_label_->setText(
          uiText("Timeline: -", "时间线：-"));
      return;
    }
    if (dataset_playback_cursor_ == 0u) {
      dataset_playback_position_label_->setText(
          uiText("Timeline 0/%1 | ready", "时间线 0/%1 | 就绪")
              .arg(event_count));
      return;
    }
    const size_t displayed = std::min(dataset_playback_cursor_, event_count);
    const uint64_t timestamp_us =
        activeDatasetTimeline()[displayed - 1u].timestamp_us;
    dataset_playback_position_label_->setText(
        uiText("Timeline %1/%2 | %3", "时间线 %1/%2 | %3")
            .arg(displayed)
            .arg(event_count)
            .arg(dataset_gnss_independent_view_
                ?uiText("RTK recording time %1 s","RTK 录制时间 %1 秒").arg(double(timestamp_us)/1e6,0,'f',3)
                :describeDatasetTimestamp(timestamp_us)));
  }

  void resetDatasetPlaybackVisualization(bool preserve_gnss = false) {
    ++lidar_dataset_generation_;
    lidar_dataset_requested_.reset();lidar_dataset_displayed_.reset();
    dataset_lidar_visual_pending_.reset();
    if(lidar_dataset_decoder_)lidar_dataset_decoder_->invalidate(lidar_dataset_generation_);
    if (!preserve_gnss) resetDatasetGnssVisualization();
    dataset_playback_imu_counts_.fill(0u);
    dataset_playback_lidar_points_ = 0u;
    dataset_playback_lidar_imu_count_ = 0u;
    if (imu_plot_ != nullptr) imu_plot_->clear();
    if (dataset_imu_plot_ != nullptr) dataset_imu_plot_->clear();
    if (dataset_imu_status_label_ != nullptr) {
      const size_t imu0_samples =
          dataset_playback_data_.onboard_imus[0].size();
      const size_t imu1_samples =
          dataset_playback_data_.onboard_imus[1].size();
      dataset_imu_status_label_->setText(
          imu0_samples == 0u && imu1_samples == 0u
              ? uiText("No onboard IMU data in the loaded dataset",
                       "已加载的数据集中没有板载 IMU 数据")
              : uiText("Ready | IMU 0: %1 | IMU 1: %2",
                       "已就绪 | IMU 0：%1 | IMU 1：%2")
                    .arg(imu0_samples)
                    .arg(imu1_samples));
      dataset_imu_status_label_->setStyleSheet(QStringLiteral(
          "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
          "border-radius: 5px; padding: 4px 8px;"));
      if (imu0_samples == 0u && imu1_samples != 0u) {
        dataset_imu1_selector_->setChecked(true);
        imu1_selector_->setChecked(true);
      } else {
        dataset_imu0_selector_->setChecked(true);
        imu0_selector_->setChecked(true);
      }
    }
    if (imu_table_ != nullptr) {
      imu_table_->setUpdatesEnabled(false);
      for (int sensor = 0; sensor < imu_table_->rowCount(); ++sensor) {
        for (int column = 1; column < imu_table_->columnCount(); ++column) {
          imu_table_->item(sensor, column)->setText(QStringLiteral("-"));
        }
      }
      imu_table_->setUpdatesEnabled(true);
      imu_table_->viewport()->update();
    }
    {
      std::lock_guard<std::mutex> lock(imu_ui_mutex_);
      pending_imu_ui_ = {};
      pending_imu_ui_dirty_.fill(false);
      for (auto& samples : pending_imu_plot_samples_) samples.clear();
    }
    if (lidar_point_cloud_widget_ != nullptr) {
      lidar_point_cloud_widget_->clearPoints();
    }
    if (dataset_lidar_point_cloud_widget_ != nullptr) {
      dataset_lidar_point_cloud_widget_->clearPoints();
    }
    if (!dataset_playback_data_.lidar_batches.empty()) {
      const QString text =
          uiText("Dataset LiDAR ready | %1 batches",
                 "数据集雷达已就绪 | %1 批")
              .arg(dataset_playback_data_.lidar_batches.size());
      const QString style = QStringLiteral(
          "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
          "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
      lidar_status_label_->setText(text);
      lidar_status_label_->setStyleSheet(style);
      dataset_lidar_status_label_->setText(text);
      dataset_lidar_status_label_->setStyleSheet(style);
    } else {
      const QString text =
          uiText("No LiDAR point data in the loaded dataset",
                 "已加载的数据集中没有雷达点云数据");
      const QString style = QStringLiteral(
          "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
          "border-radius: 6px; padding: 7px 10px; font-weight: 600;");
      lidar_status_label_->setText(text);
      lidar_status_label_->setStyleSheet(style);
      dataset_lidar_status_label_->setText(text);
      dataset_lidar_status_label_->setStyleSheet(style);
    }
    if (lidar_imu_playback_label_ != nullptr) {
      lidar_imu_playback_label_->setText(
          dataset_playback_data_.lidar_imu_samples.empty()
              ? uiText("No LiDAR IMU data in the loaded dataset",
                       "已加载的数据集中没有雷达 IMU 数据")
              : uiText("Dataset LiDAR IMU: no playback sample",
                       "数据集雷达 IMU：尚无回放样本"));
      lidar_imu_playback_label_->setStyleSheet(QStringLiteral(
          "background: #f2f4f7; color: #475467; border: 1px solid #d0d5dd;"
          "border-radius: 6px; padding: 7px 10px;"));
      dataset_lidar_imu_status_label_->setText(
          lidar_imu_playback_label_->text());
      dataset_lidar_imu_status_label_->setStyleSheet(
          lidar_imu_playback_label_->styleSheet());
    }
  }

  void resetDatasetGnssVisualization() {
    dataset_gnss_applied_=0;
    if(!dataset_gnss_view_)return;
    dataset_gnss_view_->reset();
    const auto count=dataset_playback_data_.gnss_observations.size();
    {const QSignalBlocker blocker(dataset_gnss_seek_);dataset_gnss_seek_->setRange(0,count?int(count-1):0);dataset_gnss_seek_->setValue(0);}
    dataset_gnss_seek_->setEnabled(count!=0);
    dataset_gnss_status_->setText(!count?uiText("No recorded RTK/GNSS observations","未录制到 RTK/GNSS 报文"):
      dataset_playback_data_.gnss_independent
      ?uiText("%1 recorded observations. RTK uses its own recording clock; select this tab and use Play/Pause or the slider. It is not aligned with camera/IMU time.",
              "%1 条已录制报文。RTK 使用独立录制时间；选择本页后使用播放／暂停或拖动滑条，不与相机／IMU 时刻对齐。").arg(count)
      :uiText("%1 recorded observations. Playback uses approximate reception time linked to IMU; receiver epochs are retained and are not replaced by this playback time.",
              "%1 条已录制报文。按关联 IMU 的近似接收时间回放；保留接收机原始时标，不把回放时间当作测量时间。").arg(count));
  }

  void applyDatasetGnssObservation(size_t index,bool redraw=true) {
    if(index>=dataset_playback_data_.gnss_observations.size())return;
    const auto& row=dataset_playback_data_.gnss_observations[index];
    prism::GnssObservations batch;batch.session=row.session;batch.cursor=row.sequence;
    batch.device_monotonic_ms=row.received_ms;batch.gap=row.gap;
    batch.records.push_back({row.sequence,row.received_ms,row.sentence});
    dataset_gnss_view_->apply(batch,redraw);dataset_gnss_applied_=index+1;
    if(redraw){const QSignalBlocker blocker(dataset_gnss_seek_);dataset_gnss_seek_->setValue(int(index));}
  }

  void seekDatasetGnss(uint64_t timestamp_us) {
    const auto& rows=dataset_playback_data_.gnss_observations;
    // Forward seeks continue the parser state; only backward seeks rebuild it.
    // Re-reading the full GNSS history for every slider step is quadratic.
    if (dataset_gnss_applied_ > rows.size() ||
        (dataset_gnss_applied_ && rows[dataset_gnss_applied_-1].timestamp_us > timestamp_us))
      resetDatasetGnssVisualization();
    for(size_t i=dataset_gnss_applied_;i<rows.size()&&rows[i].timestamp_us<=timestamp_us;++i)applyDatasetGnssObservation(i,false);
    if(dataset_gnss_applied_){
      const QSignalBlocker blocker(dataset_gnss_seek_);dataset_gnss_seek_->setValue(int(dataset_gnss_applied_-1));
      dataset_gnss_view_->setPlaybackAge((timestamp_us-rows[dataset_gnss_applied_-1].timestamp_us)/1000);
    }
  }

  prism::ImuSample makeDatasetImuSample(
      const DatasetPlaybackImuSample& recorded, size_t stream_index) const {
    constexpr double kStandardGravity = 9.80665;
    constexpr double kRadiansPerDegree =
        3.14159265358979323846 / 180.0;
    prism::ImuSample sample;
    sample.sensor_id = recorded.sensor_id;
    sample.sample_id = static_cast<uint32_t>(std::min<size_t>(
        stream_index, std::numeric_limits<uint32_t>::max()));
    sample.timestamp_us = recorded.timestamp_us;
    sample.timestamp_synced = true;
    for (size_t axis = 0; axis < 3u; ++axis) {
      sample.accel_mg[axis] = roundedInt32(
          recorded.acceleration_m_s2[axis] * 1000.0 / kStandardGravity);
      sample.gyro_mdps[axis] = roundedInt32(
          recorded.angular_velocity_rad_s[axis] * 1000.0 /
          kRadiansPerDegree);
    }
    return sample;
  }

  void applyDatasetImuSample(size_t sensor, size_t stream_index) {
    if (sensor >= dataset_playback_data_.onboard_imus.size() ||
        stream_index >= dataset_playback_data_.onboard_imus[sensor].size()) {
      return;
    }
    const auto& recorded =
        dataset_playback_data_.onboard_imus[sensor][stream_index];
    const prism::ImuSample sample =
        makeDatasetImuSample(recorded, stream_index);
    double sample_rate_hz = 0.0;
    if (stream_index != 0u) {
      const uint64_t previous = dataset_playback_data_.onboard_imus[sensor]
                                    [stream_index - 1u]
                                        .timestamp_us;
      if (recorded.timestamp_us > previous) {
        sample_rate_hz = 1000000.0 /
                         static_cast<double>(recorded.timestamp_us - previous);
      }
    }
    ImuUiSnapshot snapshot;
    snapshot.sample = sample;
    snapshot.received_count = stream_index + 1u;
    snapshot.sample_rate_hz = sample_rate_hz;
    dataset_playback_imu_counts_[sensor] = snapshot.received_count;
    {
      std::lock_guard<std::mutex> lock(imu_ui_mutex_);
      pending_imu_ui_[sensor] = snapshot;
    }
    const auto recorded_time = std::chrono::steady_clock::time_point(
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::microseconds(recorded.timestamp_us)));
    imu_plot_->appendSample(sample, recorded_time);
    dataset_imu_plot_->appendSample(sample, recorded_time);
    if (dataset_defer_visuals_) {
      dataset_imu_visual_dirty_[sensor] = true;
      return;
    }
    updateDatasetImuUi(sensor, snapshot);
  }

  void updateDatasetImuUi(size_t sensor, const ImuUiSnapshot& snapshot) {
    applyImuUiSnapshot(snapshot);
    imu_table_->item(static_cast<int>(sensor), 10)->setText(
        uiText("not recorded", "未录制"));
    imu_table_->item(static_cast<int>(sensor), 11)->setText(
        uiText("dataset", "数据集"));
    imu_table_->item(static_cast<int>(sensor), 12)->setText(
        uiText("dataset", "数据集"));
    dataset_imu_status_label_->setText(
        uiText("Played | IMU 0: %1/%2 | IMU 1: %3/%4",
               "已回放 | IMU 0：%1/%2 | IMU 1：%3/%4")
            .arg(dataset_playback_imu_counts_[0])
            .arg(dataset_playback_data_.onboard_imus[0].size())
            .arg(dataset_playback_imu_counts_[1])
            .arg(dataset_playback_data_.onboard_imus[1].size()));
    dataset_imu_status_label_->setStyleSheet(QStringLiteral(
        "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
        "border-radius: 5px; padding: 4px 8px;"));
  }

  bool applyDatasetLidarBatch(size_t stream_index) {
    if (stream_index >= dataset_playback_data_.lidar_batches.size()) {
      return false;
    }
    if (dataset_defer_visuals_) {
      dataset_lidar_visual_pending_ = stream_index;
      return true;
    }
    queueDatasetLidarPreview(stream_index);
    return true;
  }

  void queueDatasetLidarPreview(size_t index) {
    lidar_dataset_last_submit_=std::chrono::steady_clock::now();
    using Decoder=prism_viewer::ui::LidarPlaybackDecoder;
    if(!lidar_dataset_decoder_)lidar_dataset_decoder_=std::make_unique<Decoder>([this](Decoder::Result result) {
      post([this,result=std::move(result)] {
        if(result.generation!=lidar_dataset_generation_ || !lidar_dataset_requested_ ||
           result.index>=dataset_playback_data_.lidar_batches.size() ||
           (lidar_dataset_displayed_ && result.index<*lidar_dataset_displayed_))return;
        lidar_dataset_displayed_=result.index;
        if(!result.error.empty()) {
          const auto message=uiText("Dataset LiDAR playback failed: %1","数据集雷达回放失败：%1").arg(toQString(result.error));
          dataset_lidar_point_cloud_widget_->clearPoints();lidar_point_cloud_widget_->clearPoints();
          dataset_lidar_status_label_->setText(message);lidar_status_label_->setText(message);
          appendLog(message);setDatasetPlaybackActive(false);return;
        }
        dataset_playback_lidar_points_=result.points.size();
        lidar_point_cloud_widget_->replacePoints(result.points);
        dataset_lidar_point_cloud_widget_->replacePoints(result.points);
        updateDatasetLidarUi(result.index);
      });
    });
    const auto& batches=dataset_playback_data_.lidar_batches;
    size_t first=index,points=batches[index].point_count;
    while(first>0 && points<Decoder::kMaximumPoints && index-first+1<Decoder::kMaximumBatches) {
      --first;points+=batches[first].point_count;
    }
    lidar_dataset_requested_=index;
    lidar_dataset_decoder_->submit(lidar_dataset_generation_,first,{batches.begin()+first,batches.begin()+index+1});
  }

  void updateDatasetLidarUi(size_t stream_index) {
    const auto& batch = dataset_playback_data_.lidar_batches[stream_index];
    const QString model = QString::fromLatin1(
        prism::lidarModelName(static_cast<prism::LidarModel>(batch.model)));
    lidar_status_label_->setText(
        uiText("Dataset %1 point cloud | batch %2/%3 (id %4) | "
               "recent window %5 points | displayed %6 | %7",
               "数据集 %1 点云 | 批次 %2/%3（id %4）| "
               "最近窗口 %5 点 | 显示 %6 | %7")
            .arg(model)
            .arg(stream_index + 1u)
            .arg(dataset_playback_data_.lidar_batches.size())
            .arg(batch.batch_id)
            .arg(dataset_playback_lidar_points_)
            .arg(lidar_point_cloud_widget_->pointCount())
            .arg(describeDatasetTimestamp(batch.timestamp_us)));
    lidar_status_label_->setStyleSheet(QStringLiteral(
        "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
        "border-radius: 6px; padding: 7px 10px; font-weight: 600;"));
    dataset_lidar_status_label_->setText(lidar_status_label_->text());
    dataset_lidar_status_label_->setStyleSheet(
        lidar_status_label_->styleSheet());
  }

  void applyDatasetLidarImuSample(size_t stream_index) {
    if (stream_index >= dataset_playback_data_.lidar_imu_samples.size()) {
      return;
    }
    const DatasetPlaybackLidarImuSample& sample =
        dataset_playback_data_.lidar_imu_samples[stream_index];
    dataset_playback_lidar_imu_count_ = stream_index + 1u;
    if (dataset_defer_visuals_) {
      dataset_lidar_imu_visual_dirty_ = true;
      return;
    }
    const QString model =
        sample.model == static_cast<uint8_t>(prism::LidarModel::Mid360)
            ? QStringLiteral("Mid-360")
            : (sample.model ==
                       static_cast<uint8_t>(prism::LidarModel::Mid360S)
                   ? QStringLiteral("Mid-360S")
                   : sample.model == static_cast<uint8_t>(prism::LidarModel::Mid360L)
                         ? QStringLiteral("Mid-360L") : uiText("legacy", "旧格式"));
    lidar_imu_playback_label_->setText(
        uiText("Dataset LiDAR IMU %1/%2 | %3 | %4 | "
               "accel [%5, %6, %7] m/s² | gyro [%8, %9, %10] rad/s",
               "数据集雷达 IMU %1/%2 | %3 | %4 | "
               "加速度 [%5, %6, %7] m/s² | 角速度 [%8, %9, %10] rad/s")
            .arg(stream_index + 1u)
            .arg(dataset_playback_data_.lidar_imu_samples.size())
            .arg(model)
            .arg(describeDatasetTimestamp(sample.timestamp_us))
            .arg(sample.acceleration_m_s2[0], 0, 'f', 4)
            .arg(sample.acceleration_m_s2[1], 0, 'f', 4)
            .arg(sample.acceleration_m_s2[2], 0, 'f', 4)
            .arg(sample.angular_velocity_rad_s[0], 0, 'f', 5)
            .arg(sample.angular_velocity_rad_s[1], 0, 'f', 5)
            .arg(sample.angular_velocity_rad_s[2], 0, 'f', 5));
    lidar_imu_playback_label_->setStyleSheet(QStringLiteral(
        "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
        "border-radius: 6px; padding: 7px 10px;"));
    dataset_lidar_imu_status_label_->setText(
        lidar_imu_playback_label_->text());
    dataset_lidar_imu_status_label_->setStyleSheet(
        lidar_imu_playback_label_->styleSheet());
  }


  bool dispatchDatasetPlaybackEvent(const DatasetPlaybackEvent& event) {
    switch (event.type) {
      case DatasetPlaybackEventType::CameraFrame: {
        if (event.stream_index >= dataset_frame_count_ ||
            event.stream_index >
                static_cast<size_t>(std::numeric_limits<int>::max())) {
          return false;
        }
        const int frame = static_cast<int>(event.stream_index);
        if (dataset_defer_visuals_) {
          dataset_camera_visual_pending_ = frame;
          return true;
        }
        const QSignalBlocker blocker(dataset_frame_slider_);
        dataset_frame_slider_->setValue(frame);
        showDatasetFrame(frame);
        return true;
      }
      case DatasetPlaybackEventType::OnboardImu0:
        applyDatasetImuSample(0u, event.stream_index);
        return true;
      case DatasetPlaybackEventType::OnboardImu1:
        applyDatasetImuSample(1u, event.stream_index);
        return true;
      case DatasetPlaybackEventType::LidarPoints:
        return applyDatasetLidarBatch(event.stream_index);
      case DatasetPlaybackEventType::LidarImu:
        applyDatasetLidarImuSample(event.stream_index);
        return true;
      case DatasetPlaybackEventType::GnssObservation:
        applyDatasetGnssObservation(event.stream_index, !dataset_defer_visuals_);
        return true;
    }
    return false;
  }

  void flushDatasetPlaybackVisuals() {
    dataset_defer_visuals_ = false;
    for (size_t sensor=0; sensor<2; ++sensor) if (dataset_imu_visual_dirty_[sensor]) {
      ImuUiSnapshot snapshot;
      {std::lock_guard<std::mutex> lock(imu_ui_mutex_);snapshot=pending_imu_ui_[sensor];}
      updateDatasetImuUi(sensor, snapshot);
      dataset_imu_visual_dirty_[sensor] = false;
    }
    if (dataset_lidar_visual_pending_ && (!dataset_playback_active_ ||
        dataset_playback_cursor_>=activeDatasetTimeline().size() ||
        std::chrono::steady_clock::now()-lidar_dataset_last_submit_>=std::chrono::milliseconds(33))) {
      queueDatasetLidarPreview(*dataset_lidar_visual_pending_);
      dataset_lidar_visual_pending_.reset();
    }
    if (dataset_lidar_imu_visual_dirty_) {
      applyDatasetLidarImuSample(dataset_playback_lidar_imu_count_-1);
      dataset_lidar_imu_visual_dirty_ = false;
    }
    if (dataset_camera_visual_pending_) {
      dispatchDatasetPlaybackEvent({0, DatasetPlaybackEventType::CameraFrame,
                                    size_t(*dataset_camera_visual_pending_)});
      dataset_camera_visual_pending_.reset();
    }
    if (dataset_gnss_applied_) {
      const QSignalBlocker blocker(dataset_gnss_seek_);
      dataset_gnss_seek_->setValue(int(dataset_gnss_applied_-1));
    }
  }

  void seekDatasetPlaybackToTimestamp(uint64_t timestamp_us) {
    const auto& events=activeDatasetTimeline();
    dataset_playback_cursor_=size_t(std::upper_bound(events.begin(),events.end(),timestamp_us,
        [](uint64_t stamp,const DatasetPlaybackEvent& event){return stamp<event.timestamp_us;})-events.begin());
    if (worker_running_) {
      updateDatasetPlaybackPositionLabel();
      return;
    }
    if(dataset_gnss_independent_view_){seekDatasetGnss(timestamp_us);updateDatasetPlaybackPositionLabel();return;}
    resetDatasetPlaybackVisualization(true);
    if(!dataset_playback_data_.gnss_independent)seekDatasetGnss(timestamp_us);
    for (size_t sensor = 0; sensor < dataset_playback_data_.onboard_imus.size();
         ++sensor) {
      const auto& samples = dataset_playback_data_.onboard_imus[sensor];
      const auto found = std::upper_bound(
          samples.begin(), samples.end(), timestamp_us,
          [](uint64_t timestamp, const DatasetPlaybackImuSample& sample) {
            return timestamp < sample.timestamp_us;
          });
      if (found != samples.begin()) {
        applyDatasetImuSample(
            sensor, static_cast<size_t>((found - samples.begin()) - 1));
      }
    }
    const auto lidar = std::upper_bound(
        dataset_playback_data_.lidar_batches.begin(),
        dataset_playback_data_.lidar_batches.end(), timestamp_us,
        [](uint64_t timestamp, const DatasetPlaybackLidarBatch& batch) {
          return timestamp < batch.timestamp_us;
        });
    if (lidar != dataset_playback_data_.lidar_batches.begin()) {
      (void)applyDatasetLidarBatch(static_cast<size_t>(
          (lidar - dataset_playback_data_.lidar_batches.begin()) - 1));
    }
    const auto lidar_imu = std::upper_bound(
        dataset_playback_data_.lidar_imu_samples.begin(),
        dataset_playback_data_.lidar_imu_samples.end(), timestamp_us,
        [](uint64_t timestamp,
           const DatasetPlaybackLidarImuSample& sample) {
          return timestamp < sample.timestamp_us;
        });
    if (lidar_imu != dataset_playback_data_.lidar_imu_samples.begin()) {
      applyDatasetLidarImuSample(static_cast<size_t>(
          (lidar_imu - dataset_playback_data_.lidar_imu_samples.begin()) -
          1));
    }
    updateDatasetPlaybackPositionLabel();
  }

  void resetDatasetPlaybackPosition() {
    dataset_playback_timer_->stop();
    raw_dataset_min_generation_ = raw_dataset_generation_ + 1;
    if (dataset_frame_count_ != 0u && !dataset_gnss_independent_view_) {
      const QSignalBlocker blocker(dataset_frame_slider_);
      dataset_frame_slider_->setValue(0);
      showDatasetFrame(0);
      if (!(dataset_raw8_ && raw_dataset_.ordinal_only)) {
        seekDatasetPlaybackToTimestamp(datasetFrameTimestamp(0));
      } else {
        if (!worker_running_) resetDatasetPlaybackVisualization();
        dataset_playback_cursor_ = 0u;
        updateDatasetPlaybackPositionLabel();
      }
    } else {
      if (!worker_running_) resetDatasetPlaybackVisualization();
      dataset_playback_cursor_ = 0u;
      updateDatasetPlaybackPositionLabel();
    }
  }

  void scheduleDatasetPlaybackStep() {
    dataset_playback_timer_->stop();
    if (!dataset_playback_active_ ||
        dataset_playback_cursor_ >= activeDatasetTimeline().size()) {
      return;
    }
    const uint64_t next_timestamp_us =
        activeDatasetTimeline()[dataset_playback_cursor_].timestamp_us;
    const auto now = std::chrono::steady_clock::now();
    const uint64_t elapsed_us = static_cast<uint64_t>(
        std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::microseconds>(
                                 now - dataset_playback_anchor_wall_time_)
                                 .count()));
    const uint64_t dataset_delta_us =
        next_timestamp_us > dataset_playback_anchor_timestamp_us_
            ? next_timestamp_us - dataset_playback_anchor_timestamp_us_
            : 0u;
    const long double target_wall_us =
        static_cast<long double>(dataset_delta_us) /
        sanitizeDatasetPlaybackRate(dataset_playback_rate_);
    const long double remaining_us =
        target_wall_us - static_cast<long double>(elapsed_us);
    if (remaining_us <= 0.0L) {
      dataset_playback_timer_->start(1);
      return;
    }
    const long double rounded_ms = std::ceil(remaining_us / 1000.0L);
    const int delay_ms = static_cast<int>(std::clamp<long double>(
        rounded_ms, 16.0L,
        dataset_playback_data_.gnss_observations.empty()?prism_viewer::dataset::kDatasetPlaybackMaximumDelayMs:200));
    dataset_playback_timer_->start(delay_ms);
  }

  void restartDatasetPlaybackClock() {
    if (!dataset_playback_active_ ||
        dataset_playback_cursor_ >= activeDatasetTimeline().size()) {
      return;
    }
    dataset_playback_anchor_wall_time_ = std::chrono::steady_clock::now();
    dataset_playback_anchor_timestamp_us_ =
        dataset_playback_cursor_ == 0u
            ? activeDatasetTimeline()[0].timestamp_us
            : activeDatasetTimeline()[dataset_playback_cursor_ - 1u]
                  .timestamp_us;
    scheduleDatasetPlaybackStep();
  }

  void processDatasetPlaybackEvents() {
    if (!dataset_playback_active_) return;
    const auto now = std::chrono::steady_clock::now();
    const uint64_t elapsed_us = static_cast<uint64_t>(
        std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::microseconds>(
                                 now - dataset_playback_anchor_wall_time_)
                                 .count()));
    const long double scaled_elapsed =
        static_cast<long double>(elapsed_us) *
        sanitizeDatasetPlaybackRate(dataset_playback_rate_);
    const uint64_t remaining_timestamp_range =
        std::numeric_limits<uint64_t>::max() -
        dataset_playback_anchor_timestamp_us_;
    const uint64_t scaled_us =
        scaled_elapsed >= static_cast<long double>(remaining_timestamp_range)
            ? remaining_timestamp_range
            : static_cast<uint64_t>(scaled_elapsed);
    const uint64_t due_timestamp_us =
        dataset_playback_anchor_timestamp_us_ + scaled_us;

    constexpr size_t kMaximumEventsPerUiTurn = 4096u;
    const auto work_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(8);
    dataset_defer_visuals_ = true;
    size_t processed = 0u;
    while (dataset_playback_cursor_ <
               activeDatasetTimeline().size() &&
           activeDatasetTimeline()[dataset_playback_cursor_]
                   .timestamp_us <= due_timestamp_us &&
           processed < kMaximumEventsPerUiTurn &&
           std::chrono::steady_clock::now() < work_deadline) {
      if (!dispatchDatasetPlaybackEvent(
              activeDatasetTimeline()[dataset_playback_cursor_])) {
        flushDatasetPlaybackVisuals();
        setDatasetPlaybackActive(false);
        return;
      }
      ++dataset_playback_cursor_;
      ++processed;
    }
    flushDatasetPlaybackVisuals();
    updateDatasetPlaybackPositionLabel();
    if(dataset_gnss_applied_ && (dataset_gnss_independent_view_ || !dataset_playback_data_.gnss_independent)) {
      const auto stamp=dataset_playback_data_.gnss_observations[dataset_gnss_applied_-1].timestamp_us;
      dataset_gnss_view_->setPlaybackAge(due_timestamp_us>stamp?(due_timestamp_us-stamp)/1000:0);
    }
    if (dataset_playback_cursor_ >= activeDatasetTimeline().size()) {
      setDatasetPlaybackActive(false);
      return;
    }
    if (activeDatasetTimeline()[dataset_playback_cursor_]
                .timestamp_us <= due_timestamp_us) {
      dataset_playback_timer_->start(1);
      return;
    }
    scheduleDatasetPlaybackStep();
  }

  void setDatasetPlaybackActive(bool active) {
    dataset_playback_timer_->stop();
    if(!active && dataset_lidar_visual_pending_) {
      queueDatasetLidarPreview(*dataset_lidar_visual_pending_);
      dataset_lidar_visual_pending_.reset();
    }
    if (active && !activeDatasetTimeline().empty() &&
        !worker_running_ && !rosbag_export_running_) {
      if (dataset_playback_cursor_ >=
          activeDatasetTimeline().size()) {
        resetDatasetPlaybackPosition();
      }
      // A seek consumes all events at the first timestamp. A single
      // trigger with no later samples is already at the end after reset.
      dataset_playback_active_ = dataset_playback_cursor_ < activeDatasetTimeline().size();
      restartDatasetPlaybackClock();
    } else {
      dataset_playback_active_ = false;
    }
    updateDatasetPlaybackControls();
  }

  void openRecordedDataset() {
    setDatasetPlaybackActive(false);
    const QString initial =
        loaded_dataset_root_.isEmpty() ? QDir::homePath()
                                       : loaded_dataset_root_;
    const QString directory = QFileDialog::getExistingDirectory(
        this, uiText("Open recorded Prism dataset", "打开已录制的 Prism 数据集"),
        initial,
        QFileDialog::ShowDirsOnly | QFileDialog::DontUseNativeDialog);
    if (!directory.isEmpty()) loadRecordedDataset(directory, true);
  }

  QString describeTimestampValidation(
      const DatasetTimestampSummary& summary) const {
    if (summary.rows == 0u) return uiText("not present", "不存在");
    if (summary.rows == 1u) {
      return uiText("1 record", "1 条记录");
    }
    return uiText(
               "%1 records, median/min/max interval %2 / %3 / %4 us, "
               "discontinuities %5",
               "%1 条记录，中位/最小/最大间隔 %2 / %3 / %4 us，跳变 %5")
        .arg(summary.rows)
        .arg(summary.median_interval_us)
        .arg(summary.minimum_interval_us)
        .arg(summary.maximum_interval_us)
        .arg(summary.discontinuities);
  }

  QString formatDatasetValidationReport(
      const DatasetValidationResult& validation,
      const QString& directory) const {
    QString report =
        uiText("Dataset: %1\nResult: %2\nFormat: %3\nChecked records: "
               "%4\nErrors: %5  Warnings: %6\n\n",
               "数据集：%1\n结果：%2\n格式：%3\n已检查记录：%4\n"
               "错误：%5  警告：%6\n\n")
            .arg(directory)
            .arg(validation.valid
                     ? (validation.warningCount() == 0u
                            ? uiText("VALID", "有效")
                            : uiText("VALID WITH WARNINGS", "有效，但有警告"))
                     : uiText("INVALID", "无效"))
            .arg(!validation.format_name.empty() ? toQString(validation.format_name) : validation.format_version == 0u
                     ? uiText("legacy / unspecified", "旧版或未声明")
                     : QStringLiteral("prism-dataset-v%1")
                           .arg(validation.format_version))
            .arg(validation.checked_records)
            .arg(validation.errorCount())
            .arg(validation.warningCount());
    report.prepend(uiText("Model: %1\n", "机型：%1\n").arg(
        validation.device_model.empty() ? uiText("Invalid metadata", "元数据无效")
                                        : toQString(validation.device_model)));
    for (size_t camera = 0; camera < validation.cameras.size(); ++camera) {
      report += QStringLiteral("Camera%1: %2\n")
                    .arg(camera)
                    .arg(describeTimestampValidation(
                        validation.cameras[camera]));
    }
    for (size_t imu = 0; imu < validation.onboard_imus.size(); ++imu) {
      report += QStringLiteral("IMU%1: %2\n")
                    .arg(imu)
                    .arg(describeTimestampValidation(
                        validation.onboard_imus[imu]));
    }
    report += QStringLiteral("LiDAR: %1\nLiDAR IMU: %2\n")
                  .arg(describeTimestampValidation(validation.lidar),
                       describeTimestampValidation(validation.lidar_imu));
    report += QStringLiteral(
                  "Time sync: %1 snapshots (provider transitions %2)\n")
                  .arg(validation.time_sync_samples)
                  .arg(validation.time_sync_provider_transitions);
    if (!validation.issues.empty()) report += QLatin1Char('\n');
    for (const auto& issue : validation.issues) {
      const QString severity =
          issue.severity == DatasetValidationSeverity::Error
              ? uiText("ERROR", "错误")
              : uiText("WARNING", "警告");
      QString location = toQString(issue.file);
      if (issue.line != 0u) {
        location += QStringLiteral(":%1").arg(issue.line);
      }
      if (!location.isEmpty()) location += QStringLiteral(": ");
      report += QStringLiteral("[%1] %2%3\n")
                    .arg(severity, location, toQString(issue.message));
    }
    return report;
  }

  DatasetValidationResult runDatasetValidation(
      const QString& directory, bool show_progress) {
    QProgressDialog progress(
        uiText("Validating dataset...", "正在验证数据集……"),
        uiText("Cancel", "取消"), 0, 0, this);
    progress.setWindowTitle(
        uiText("Validate Dataset", "验证数据集"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(show_progress ? 0 : 1000);
    if (show_progress) progress.show();
    auto result = validatePrismDataset(
        toFilesystemPath(directory),
        [&progress](uint64_t checked, const std::string& file) {
          progress.setLabelText(
              uiText("Checking %1\n%2 records", "正在检查 %1\n%2 条记录")
                  .arg(toQString(file))
                  .arg(checked));
          QApplication::processEvents();
        },
        [&progress]() {
          QApplication::processEvents();
          return progress.wasCanceled();
        });
    progress.close();
    return result;
  }

  void validateRecordedDataset() {
    QString directory = loaded_dataset_root_;
    if (directory.isEmpty()) {
      directory = QFileDialog::getExistingDirectory(
          this, uiText("Select Prism dataset to validate",
                       "选择要验证的 Prism 数据集"),
          QDir::homePath(),
          QFileDialog::ShowDirsOnly | QFileDialog::DontUseNativeDialog);
    }
    if (directory.isEmpty()) return;
    const DatasetValidationResult validation =
        runDatasetValidation(directory, true);
    if (validation.cancelled) return;
    const QString report = formatDatasetValidationReport(validation, directory);
    appendLog(QStringLiteral("Dataset validation %1: %2 errors=%3 warnings=%4")
                  .arg(validation.valid ? QStringLiteral("passed")
                                        : QStringLiteral("failed"),
                       directory)
                  .arg(validation.errorCount())
                  .arg(validation.warningCount()));
    QMessageBox message(this);
    message.setWindowTitle(uiText("Dataset validation", "数据集验证"));
    message.setIcon(!validation.valid
                        ? QMessageBox::Critical
                        : (validation.warningCount() != 0u
                               ? QMessageBox::Warning
                               : QMessageBox::Information));
    message.setText(
        validation.valid
            ? (validation.warningCount() == 0u
                   ? uiText("The dataset is valid.", "数据集有效。")
                   : uiText("The dataset is valid, but timestamp or data "
                            "warnings were found.",
                            "数据集有效，但发现时间戳或数据警告。"))
            : uiText("The dataset is invalid.", "数据集无效。"));
    message.setInformativeText(
        uiText("Checked %1 records. Errors: %2, warnings: %3.",
               "已检查 %1 条记录。错误：%2，警告：%3。")
            .arg(validation.checked_records)
            .arg(validation.errorCount())
            .arg(validation.warningCount()));
    message.setDetailedText(report);
    message.exec();
  }

  template<class Result, class Operation>
  Result runDirectoryExport(const QString& title, const QString& progressText, Operation operation) {
    QProgressDialog progress(uiText("Preparing export...", "正在准备导出……"),uiText("Cancel", "取消"),0,0,this);
    progress.setWindowTitle(title);progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);progress.setAutoClose(false);
    connect(&progress,&QProgressDialog::canceled,this,[this] { directory_export_cancel_=true; });
    directory_export_cancel_=false;directory_export_running_=true;rosbag_export_running_=true;refreshControls();progress.show();
    // The worker never accesses Qt widgets. Only a small progress mailbox crosses threads.
    std::mutex mutex;uint64_t count=0;std::string stream;
    Result result;
    try {
      auto future=std::async(std::launch::async,[&] {
        return operation(
            [&](uint64_t n,const std::string& name){std::lock_guard<std::mutex> lock(mutex);count=n;stream=name;},
            [&]{return directory_export_cancel_.load();});
      });
      QEventLoop loop;QTimer timer;
      connect(&timer,&QTimer::timeout,&loop,[&] {
        {std::lock_guard<std::mutex> lock(mutex);if(!stream.empty())progress.setLabelText(
            progressText.arg(toQString(stream)).arg(count));}
        if(future.wait_for(std::chrono::milliseconds(0))==std::future_status::ready)loop.quit();
      });
      timer.start(50);loop.exec();timer.stop();result=future.get();
    }catch(const std::exception& e){result.error=e.what();}
    progress.close();directory_export_running_=false;rosbag_export_running_=false;refreshControls();
    return result;
  }

  void exportLoadedDatasetCommon() {
    if(loaded_dataset_root_.isEmpty()||worker_running_||rosbag_export_running_||dataset_recorder_.isActive()||rawRecordingActive())return;
    setDatasetPlaybackActive(false);
    const auto parent=QFileDialog::getExistingDirectory(this,
        uiText("Choose where to save the common dataset", "选择通用数据集的保存位置"),QFileInfo(loaded_dataset_root_).absolutePath(),
        QFileDialog::ShowDirsOnly|QFileDialog::DontUseNativeDialog);
    if(parent.isEmpty()||worker_running_||rosbag_export_running_||dataset_recorder_.isActive()||rawRecordingActive())return;
    const auto base=QDir(parent).filePath(QFileInfo(loaded_dataset_root_).fileName()+QStringLiteral("-common"));
    QString output=base;for(unsigned n=2;QFileInfo::exists(output);++n)output=base+QStringLiteral("-%1").arg(n);
    const auto source=toFilesystemPath(loaded_dataset_root_),destination=toFilesystemPath(output);
    const auto result=runDirectoryExport<prism_viewer::dataset::CommonExportResult>(
        uiText("Export Common Dataset", "导出通用数据集"),
        uiText("Exporting %1 · %2 records", "正在导出 %1 · %2 条记录"),
        [source,destination](const auto& progress,const auto& cancelled) {
          return prism_viewer::dataset::exportCommonDataset(source,destination,progress,cancelled);
        });
    if(result.success)QMessageBox::information(this,uiText("Dataset exported", "数据集已导出"),
        uiText("Saved to:\n%1\n\nCamera 0/1/2/3: %2 / %3 / %4 / %5 images\nIMU 0/1: %6 / %7 samples\nLiDAR: %8 points in %9 PCD files\nLiDAR IMU: %10 samples\n\nIncludes available RTK/GNSS data, timestamps and device metadata. See export.json and README.txt for missing streams and time domains.",
               "已保存到：\n%1\n\n相机 0/1/2/3：%2 / %3 / %4 / %5 张\nIMU 0/1：%6 / %7 个样本\n雷达：%8 个点，%9 个 PCD 文件\n雷达 IMU：%10 个样本\n\n包含已录制的 RTK/GNSS 数据、时间戳和设备元数据。缺失数据流和时间域说明见 export.json、README.txt。")
        .arg(output).arg(result.images[0]).arg(result.images[1]).arg(result.images[2]).arg(result.images[3])
        .arg(result.imu_samples[0]).arg(result.imu_samples[1]).arg(result.lidar_points).arg(result.lidar_files).arg(result.lidar_imu_samples));
    else if(!result.cancelled)QMessageBox::warning(this,uiText("Dataset export failed", "数据集导出失败"),toQString(result.error));
  }

  void exportLoadedDatasetImages(ImageSequenceFormat format) {
    if (!dataset_image_export_available_ || loaded_dataset_root_.isEmpty() || worker_running_ || rosbag_export_running_ ||
        dataset_recorder_.isActive() || rawRecordingActive()) return;
    setDatasetPlaybackActive(false);
    const auto parent = QFileDialog::getExistingDirectory(this,
        uiText("Choose where to save the image sequence", "选择图片序列的保存位置"), QFileInfo(loaded_dataset_root_).absolutePath(),
        QFileDialog::ShowDirsOnly | QFileDialog::DontUseNativeDialog);
    if (parent.isEmpty()) return;
    if (worker_running_ || rosbag_export_running_ || dataset_recorder_.isActive() || rawRecordingActive()) return;
    const bool png=format==ImageSequenceFormat::Png;
    const auto output=prism_viewer::dataset::nextImageSequencePath(loaded_dataset_root_,parent,format);
    const auto source=toFilesystemPath(loaded_dataset_root_),destination=toFilesystemPath(output);
    const auto result=runDirectoryExport<prism_viewer::dataset::ImageSequenceExportResult>(
        png?uiText("Export PNG Images", "导出 PNG 图片序列"):uiText("Export Images", "导出图片序列"),
        uiText("%1 · %2 images exported", "%1 · 已导出 %2 张图片"),
        [source,destination,format](const auto& progress,const auto& cancelled) {
          return prism_viewer::dataset::exportImageSequence(source,destination,progress,cancelled,format);
        });
    if(result.success) {
      const auto detail=png
        ? uiText("PNG preserves decoded JPEG pixels and native RAW8 Bayer samples.",
                 "PNG 保留 JPEG 解码后的像素和 RAW8 原生 Bayer 像素。")
        : uiText("JPEG is unchanged. RAW8 PNG preserves native Bayer pixels.",
                 "JPEG 保留原始内容。RAW8 PNG 保留原生 Bayer 像素。");
      QMessageBox::information(this,uiText("Images exported", "图片序列已导出"),
        uiText("Saved to\n%1\n\nCamera 0/1/2/3: %2 / %3 / %4 / %5\n%6 Each folder includes frames.csv.",
               "已保存到\n%1\n\n相机 0/1/2/3：%2 / %3 / %4 / %5 张\n%6各目录包含 frames.csv。")
        .arg(output).arg(result.images[0]).arg(result.images[1]).arg(result.images[2]).arg(result.images[3]).arg(detail));
    } else if(!result.cancelled)QMessageBox::warning(this,uiText("Image export failed", "图片导出失败"),toQString(result.error));
  }

  void exportLoadedDatasetRosbag(RosbagFormat format) {
    if (loaded_dataset_root_.isEmpty() || dataset_metadata_only_ || dataset_raw8_ || worker_running_ ||
        rosbag_export_running_ ||
        dataset_recorder_.isActive()) {
      return;
    }
    const bool ros2 = format == RosbagFormat::Ros2;
    const QString format_label =
        ros2 ? QStringLiteral("ROS2") : QStringLiteral("ROS1");
    const QFileInfo dataset_info(loaded_dataset_root_);
    const QString suggested =
        dataset_info.dir().filePath(dataset_info.fileName() +
                                    (ros2 ? QStringLiteral(".rosbag2")
                                          : QStringLiteral(".bag")));
    QString output = QFileDialog::getSaveFileName(
        this,
        ros2 ? uiText("Export Prism dataset to ROS2 bag directory",
                      "将 Prism 数据集导出为 ROS2 Bag 目录")
             : uiText("Export Prism dataset to ROS1 bag",
                      "将 Prism 数据集导出为 ROS1 Bag"),
        suggested,
        ros2 ? uiText("ROS2 bag directory (*.rosbag2)",
                      "ROS2 Bag 目录 (*.rosbag2)")
             : uiText("ROS1 bag (*.bag)", "ROS1 Bag (*.bag)"),
        nullptr,
        QFileDialog::DontUseNativeDialog);
    if (output.isEmpty()) return;
    if (QFileInfo(output).suffix().isEmpty()) {
      output += ros2 ? QStringLiteral(".rosbag2") : QStringLiteral(".bag");
    }
    if (worker_running_) {
      appendLog(QStringLiteral(
                    "%1 bag export cancelled because live capture started")
                    .arg(format_label));
      refreshControls();
      return;
    }

    const bool output_exists = QFileInfo::exists(output);
    if (output_exists) {
      const auto answer = QMessageBox::question(
          this, uiText("Replace ROS bag output?", "替换 ROS Bag 输出？"),
          uiText("The output file or directory already exists. Replace it "
                 "after conversion finishes successfully?\n%1",
                 "输出文件或目录已经存在。转换成功后是否替换？\n%1")
              .arg(output),
          QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
      if (answer != QMessageBox::Yes) return;
    }

    QProgressDialog progress(
        ros2 ? uiText("Preparing ROS2 bag...", "正在准备 ROS2 Bag……")
             : uiText("Preparing ROS1 bag...", "正在准备 ROS1 Bag……"),
        uiText("Cancel", "取消"), 0, 1000, this);
    progress.setWindowTitle(
        uiText("Export ROS Bag", "导出 ROS Bag"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    progress.show();

    rosbag_export_running_ = true;
    refreshControls();
    appendLog(QStringLiteral("%1 bag export started: dataset=%2 output=%3")
                  .arg(format_label, loaded_dataset_root_, output));
    const auto result = prism_viewer::dataset::exportDatasetToRosbag(
        toFilesystemPath(loaded_dataset_root_), toFilesystemPath(output),
        format, output_exists,
        [&progress](const prism_viewer::dataset::RosbagExportProgress& state) {
          const uint64_t scaled =
              state.total_records == 0
                  ? 0
                  : std::min<uint64_t>(
                        1000u, state.completed_records * 1000u /
                                   state.total_records);
          progress.setValue(static_cast<int>(scaled));
          progress.setLabelText(
              toQString(state.stage) + QStringLiteral("\n%1 / %2")
                                           .arg(state.completed_records)
                                           .arg(state.total_records));
          QApplication::processEvents();
        },
        [&progress]() {
          QApplication::processEvents();
          return progress.wasCanceled();
        });
    rosbag_export_running_ = false;
    progress.close();
    refreshControls();

    if (result.success) {
      if (result.synchronization_not_asserted) {
        const auto notice = uiText(
            "Source timestamps were preserved. Cross-sensor synchronization and UTC are not guaranteed. "
            "This status is recorded in /prism/recording_info in the bag.",
            "已保留原始时间戳，未保证各传感器同步或 UTC 时间。此状态已写入 Bag 的 /prism/recording_info 话题。");
        appendLog(notice);
        QMessageBox::warning(this, uiText("Recording time status", "录制时间状态"), notice);
      }
      appendLog(
          QStringLiteral("%1 bag export complete: %2 camera=%3 "
                         "camera_exposure=%4 onboard_imu=%5 lidar_imu=%6 "
                         "lidar_batches=%7 lidar_points=%8 bytes=%9 gnss=%10 rtk=%11 gnss_quality=%12 "
                         "onboard_imu_batches=%13 lidar_imu_batches=%14")
              .arg(format_label)
              .arg(output)
              .arg(result.camera_messages)
              .arg(result.camera_exposure_messages)
              .arg(result.imu_messages)
              .arg(result.lidar_imu_messages)
              .arg(result.lidar_messages)
              .arg(result.lidar_points)
              .arg(result.output_bytes)
              .arg(result.gnss_positions).arg(result.rtk_positions).arg(result.gnss_quality_messages)
              .arg(result.imu_batch_messages).arg(result.lidar_imu_batch_messages));
      QMessageBox::information(
          this, uiText("ROS bag exported", "ROS Bag 已导出"),
          uiText("Saved %1 bag:\n%2\n\nCamera image messages: %3\n"
                 "Camera exposure messages: %4\n"
                 "Onboard IMU messages: %5\nLiDAR IMU messages: %6\n"
                 "LiDAR clouds: %7 (%8 points)\nGNSS / RTK positions: %9 / %10\nGNSS quality records: %11\n"
                 "BatchIMU messages (onboard / LiDAR): %12 / %13\n"
                 "GNSS/RTK bag timing is approximate receive time; measurement stamps remain unknown.",
                 "已保存 %1 Bag：\n%2\n\n相机图像消息：%3\n"
                 "相机曝光消息：%4\n板载 IMU 消息：%5\n"
                 "雷达 IMU 消息：%6\nLiDAR 点云：%7 批（%8 点）\nGNSS / RTK 定位：%9 / %10\nGNSS 质量记录：%11\n"
                 "BatchIMU 消息（板载 / 雷达）：%12 / %13\n"
                 "GNSS/RTK 的 Bag 时间为近似接收时间，测量时间戳保留为未知。")
              .arg(format_label)
              .arg(output)
              .arg(result.camera_messages)
              .arg(result.camera_exposure_messages)
              .arg(result.imu_messages)
              .arg(result.lidar_imu_messages)
              .arg(result.lidar_messages)
              .arg(result.lidar_points)
              .arg(result.gnss_positions).arg(result.rtk_positions).arg(result.gnss_quality_messages)
              .arg(result.imu_batch_messages).arg(result.lidar_imu_batch_messages));
      return;
    }
    if (result.cancelled) {
      appendLog(QStringLiteral("%1 bag export cancelled: %2")
                    .arg(format_label, output));
      return;
    }
    const QString error = toQString(result.error);
    appendLog(QStringLiteral("%1 bag export failed: %2")
                  .arg(format_label, error));
    QMessageBox::critical(
        this, uiText("ROS bag export failed", "ROS Bag 导出失败"), error);
  }

  void loadRecordedDataset(const QString& directory, bool show_errors) {
    setDatasetPlaybackActive(false);
    ++lidar_dataset_generation_;
    lidar_dataset_requested_.reset();lidar_dataset_displayed_.reset();
    if(lidar_dataset_decoder_)lidar_dataset_decoder_->invalidate(lidar_dataset_generation_);
    raw_dataset_min_generation_ = ++raw_dataset_generation_;
    dataset_image_export_available_=false;
    refreshControls();
    const auto root = toFilesystemPath(directory);
    prism_viewer::dataset::DatasetIdentity identity;
    try {
      identity = prism_viewer::dataset::readDatasetIdentity(root);
    } catch (const std::exception& error) {
      if (show_errors) QMessageBox::warning(this,
          uiText("Invalid dataset metadata", "数据集元数据无效"), toQString(error.what()));
      return;
    }
    dataset_gnss_independent_view_=false;
    const auto openImagesWithoutPlayback = [&]() {
      prism_viewer::dataset::ImageSequenceIndex index;
      try {
        index = prism_viewer::dataset::inspectImageSequence(root);
      } catch (const std::exception&) {
        return false;
      }
      ++raw_dataset_generation_;dataset_raw8_=false;raw_dataset_={};dataset_metadata_only_=true;
      dataset_camera_entries_={};dataset_playback_data_={};dataset_frame_count_=0;dataset_current_frame_=0;dataset_playback_cursor_=0;
      dataset_images_={};loaded_dataset_root_=directory;dataset_path_label_->setText(directory);dataset_path_label_->setToolTip(directory);
      dataset_camera_zoom_dialog_->hide();resetDatasetPlaybackVisualization();
      {const QSignalBlocker blocker(dataset_frame_slider_);dataset_frame_slider_->setRange(0,0);dataset_frame_slider_->setValue(0);}
      dataset_frame_slider_->setEnabled(false);dataset_frame_jump_spin_->setEnabled(false);dataset_frame_jump_button_->setEnabled(false);
      for(auto* label:dataset_image_labels_)label->clearImage(uiText("Use Export Images to extract this recording", "使用“导出图片序列”提取本段录制"));
      dataset_image_export_available_=true;
      dataset_summary_label_->setText(uiText("%5 · Images %1 / %2 / %3 / %4 · Image sequence export available",
          "%5 · 帧数 %1 / %2 / %3 / %4 · 可导出图片序列")
          .arg(index.cameras[0].size()).arg(index.cameras[1].size()).arg(index.cameras[2].size()).arg(index.cameras[3].size())
          .arg(toQString(identity.model)));
      dataset_summary_label_->show();
      dataset_details_->setPlainText(uiText("Original JPEG / native RAW8 PNG. Per-camera timestamps are preserved in CSV; no synchronized grouping is inferred. Timeline playback is unavailable for this recording.",
          "导出原始 JPEG／原生 RAW8 PNG。各相机时间戳保存在 CSV 中，不推定为同步帧组。本段录制不支持时间轴回放。"));
      updateDatasetPlaybackControls();refreshControls();return true;
    };
    if (identity.raw8_recording || identity.mixed_recording) {
      // Clear old data even if the new recording fails validation.
      ++raw_dataset_generation_;
      dataset_raw8_ = true;
      if (auto* group = findChild<QGroupBox*>(QStringLiteral("datasetCameraTab")))
        group->setTitle(uiText("Recorded camera samples (independent timing)", "相机录制样本（独立时间）"));
      raw_dataset_ = {};
      dataset_metadata_only_ = true;
      dataset_camera_entries_ = {};
      dataset_playback_data_ = {};
      dataset_frame_count_ = 0;
      dataset_current_frame_ = 0;
      dataset_playback_cursor_ = 0;
      loaded_dataset_root_ = directory;
      dataset_path_label_->setText(directory);
      dataset_path_label_->setToolTip(directory);
      const auto message = uiText(
          "Model: %1 | Loading camera indexes. ROS bag export is unavailable for this format.",
          "机型：%1 | 正在读取相机索引。此格式暂不支持 ROS Bag 导出。")
          .arg(toQString(identity.model));
      dataset_summary_label_->setText(message);
      dataset_summary_label_->show();
      dataset_summary_label_->setStyleSheet(QStringLiteral(
          "background: #fffaeb; color: #93370d; border: 1px solid #fedf89; padding: 8px 10px;"));
      dataset_details_->setPlainText(QStringLiteral("device_model=%1\nroot=%2")
          .arg(toQString(identity.model), directory));
      { const QSignalBlocker blocker(dataset_frame_slider_);
        dataset_frame_slider_->setRange(0,0);dataset_frame_slider_->setValue(0); }
      dataset_frame_slider_->setEnabled(false);
      dataset_frame_jump_spin_->setEnabled(false);
      dataset_frame_jump_button_->setEnabled(false);
      dataset_frame_label_->setText(uiText("Frame: -", "帧：-"));
      for (auto* label : dataset_image_labels_) {
        label->clearImage(message);label->setToolTip(QString());
      }
      dataset_camera_zoom_dialog_->hide();
      dataset_images_ = {};
      resetDatasetPlaybackVisualization();
      updateDatasetPlaybackPositionLabel();
      refreshControls();
      try {
        raw_dataset_ = prism_viewer::dataset::loadRaw8Dataset(root);
        if (raw_dataset_.timestamps.empty()) throw std::runtime_error("No recorded camera images");
        dataset_image_export_available_=true;
        dataset_camera_entries_ = raw_dataset_.cameras;
        dataset_frame_count_ = raw_dataset_.timestamps.size();
        // Profile recordings keep companion streams in the same directory.
        // Unknown camera timing permits ordinal image browsing, but must not
        // become a fabricated clock for IMU or LiDAR playback.
        std::string playback_error;
        if (!loadDatasetPlaybackData(root, raw_dataset_.ordinal_only
                ? std::vector<uint64_t>{} : raw_dataset_.timestamps,
                &dataset_playback_data_, &playback_error)) {
          throw std::runtime_error("Cannot load companion sensor streams: " + playback_error);
        }
        dataset_metadata_only_ = false;
        const auto drops = raw_dataset_.dropped[0] + raw_dataset_.dropped[1] + raw_dataset_.dropped[2] + raw_dataset_.dropped[3];
        dataset_summary_label_->setText(uiText(
            "Model: %1 | %7 | Frames %2 / %3 / %4 / %5 | Recorded drops: %6 | Original per-frame timing retained",
            "机型：%1 | %7 | 帧数 %2 / %3 / %4 / %5 | 录制丢帧：%6 | 保留各帧原始时标")
            .arg(toQString(identity.model)).arg(raw_dataset_.cameras[0].size()).arg(raw_dataset_.cameras[1].size())
            .arg(raw_dataset_.cameras[2].size()).arg(raw_dataset_.cameras[3].size()).arg(drops)
            .arg(raw_dataset_.mixed?uiText("JPEG + 12M RAW8 grayscale","JPEG + 12M RAW8 灰度"):
                uiText("RAW8 lossless · grayscale display","RAW8 无损 · 灰度显示")));
        dataset_summary_label_->setText(dataset_summary_label_->text() + uiText(
            " | IMU %1/%2 | LiDAR %3 batches | LiDAR IMU %4 | RTK/GNSS %5",
            " | IMU %1/%2 | 雷达 %3 批 | 雷达 IMU %4 | RTK/GNSS %5")
            .arg(dataset_playback_data_.onboard_imus[0].size())
            .arg(dataset_playback_data_.onboard_imus[1].size())
            .arg(dataset_playback_data_.lidar_batches.size())
            .arg(dataset_playback_data_.lidar_imu_samples.size()).arg(dataset_playback_data_.gnss_observations.size()));
        QString details = QStringLiteral("device_model=%1\nformat=%2\n").arg(toQString(identity.model),
            raw_dataset_.mixed?QStringLiteral("prism-mixed-dataset-v1"):QStringLiteral("prism-raw8-dataset-v1"));
        for (size_t c = 0; c < 4; ++c)
          details += QStringLiteral("camera%1_images=%2\ncamera%1_dropped=%3\n").arg(c).arg(raw_dataset_.cameras[c].size()).arg(raw_dataset_.dropped[c]);
        details += uiText("\nIndexes and image headers checked. Validate reads the camera streams.\nJPEG is displayed as recorded; RAW8 uses native grayscale pixels. Source files are unchanged.\nROS bag export is not supported for this format.",
            "\n已检查索引和帧头。可使用“验证”检查相机流。\nJPEG 按录制画面显示；RAW8 使用原生灰度像素，不修改原始文件。\n此格式暂不支持 ROS Bag 导出。");
        details += uiText("\nCompanion IMU and LiDAR samples play using their recorded timestamps; UTC alignment is not inferred.",
            "\nIMU 与雷达样本按已记录的时间戳回放，不推定 UTC 对齐。");
        if (raw_dataset_.ordinal_only) details += uiText(
            "\nCamera timing is unavailable: images can be browsed by frame; sensor playback does not move the images.",
            "\n相机时标不可用：图像可按帧浏览，传感器回放不会带动图像。");
        dataset_details_->setPlainText(details);
        { const QSignalBlocker blocker(dataset_frame_slider_);
          dataset_frame_slider_->setRange(0, int(dataset_frame_count_)-1); dataset_frame_slider_->setValue(0); }
        { const QSignalBlocker blocker(dataset_frame_jump_spin_);
          dataset_frame_jump_spin_->setRange(1, int(dataset_frame_count_)); dataset_frame_jump_spin_->setValue(1); }
        dataset_frame_slider_->setEnabled(true);
        dataset_sensor_tabs_->setCurrentIndex(0);
        resetDatasetPlaybackVisualization();
        showDatasetFrame(0);
        if (!raw_dataset_.ordinal_only) seekDatasetPlaybackToTimestamp(datasetFrameTimestamp(0));
        else updateDatasetPlaybackPositionLabel();
        updateDatasetPlaybackControls(); refreshControls();
      } catch (const std::exception& error) {
        raw_dataset_ = {};
        dataset_camera_entries_ = {}; dataset_playback_data_ = {}; dataset_frame_count_ = 0;
        dataset_metadata_only_ = true;
        resetDatasetPlaybackVisualization(); updateDatasetPlaybackPositionLabel();
        dataset_summary_label_->setText(uiText("Model: %1 | Dataset could not be opened: %2", "机型：%1 | 无法打开数据集：%2").arg(toQString(identity.model), toQString(error.what())));
        // Image extraction preserves independent source rows and does not need
        // the older playback reader's synchronized cadence assumptions.
        try {
          (void)prism_viewer::dataset::inspectImageSequence(root);
          dataset_image_export_available_=true;
          dataset_summary_label_->setText(dataset_summary_label_->text()+uiText(" | Image export is available", " | 仍可导出图片序列"));
        } catch(const std::exception&) {dataset_image_export_available_=false;}
        refreshControls();
        if (show_errors) QMessageBox::warning(this, uiText("Unable to open dataset", "无法打开数据集"), toQString(error.what()));
      }
      return;
    }
    std::array<std::vector<DatasetImageEntry>, 4> camera_entries;
    const TumFileSummary imu0 = summarizeTumFile(root / "imu0.tum");
    const TumFileSummary imu1 = summarizeTumFile(root / "imu1.tum");
    const TumFileSummary lidar = summarizeTumFile(root / "lidar.tum");
    const TumFileSummary lidar_imu = summarizeTumFile(root / "lidar_imu.tum");

    size_t camera_index_count = 0;
    std::string camera_index_error;
    if (!inspectDatasetCameraIndexes(root, camera_entries.size(),
                                     &camera_index_count,
                                     &camera_index_error)) {
      if (show_errors) {
        QMessageBox::critical(
            this, uiText("Unable to open dataset", "无法打开数据集"),
            uiText("Cannot inspect camera indexes in:\n%1\n\n%2",
                   "无法检查以下目录中的相机索引：\n%1\n\n%2")
                .arg(directory, toQString(camera_index_error)));
      }
      return;
    }
    if (camera_index_count != 0 &&
        camera_index_count != camera_entries.size()) {
      if (openImagesWithoutPlayback()) return;
      if (show_errors) {
        QMessageBox::critical(
            this, uiText("Unable to open dataset", "无法打开数据集"),
            uiText("The dataset has an incomplete set of camera indexes. "
                   "Expected cam0.tum through cam3.tum.\n%1",
                   "数据集中的相机索引不完整，应包含 cam0.tum 到 "
                   "cam3.tum。\n%1")
                .arg(directory));
      }
      return;
    }

    const bool has_cameras = camera_index_count == camera_entries.size();
    std::string error;
    size_t complete_frames = 0;
    if (has_cameras) {
      for (size_t camera = 0; camera < camera_entries.size(); ++camera) {
        if (!loadDatasetImageIndex(root, camera, &camera_entries[camera],
                                   &error)) {
          if (openImagesWithoutPlayback()) return;
          if (show_errors) {
            QMessageBox::critical(
                this, uiText("Unable to open dataset", "无法打开数据集"),
                uiText("%1\n%2", "%1\n%2")
                    .arg(directory, toQString(error)));
          }
          return;
        }
      }
      complete_frames = camera_entries[0].size();
      for (const auto& entries : camera_entries) {
        complete_frames = std::min(complete_frames, entries.size());
      }
    }

    if (complete_frames == 0 && imu0.rows == 0 && imu1.rows == 0 &&
        lidar.rows == 0 && lidar_imu.rows == 0 && !std::filesystem::exists(root/"gnss_observations.csv")) {
      if (openImagesWithoutPlayback()) return;
      if (show_errors) {
        QMessageBox::warning(
            this, uiText("Empty dataset", "空数据集"),
            uiText("No camera, onboard IMU, LiDAR point, LiDAR IMU, or "
                   "GPS/RTK records were found.",
                   "没有找到相机、板载 IMU、雷达点云、雷达 IMU 或 "
                   "GPS/RTK 数据。"));
      }
      return;
    }

    std::vector<uint64_t> camera_timestamps;
    camera_timestamps.reserve(complete_frames);
    for (size_t frame = 0; frame < complete_frames; ++frame) {
      camera_timestamps.push_back(camera_entries[0][frame].timestamp_us);
    }
    DatasetPlaybackData playback_data;
    if (!loadDatasetPlaybackData(root, camera_timestamps, &playback_data,
                                 &error)) {
      if (openImagesWithoutPlayback()) return;
      if (show_errors) {
        QMessageBox::critical(
            this, uiText("Unable to open dataset", "无法打开数据集"),
            uiText("Cannot prepare the sensor playback timeline in:\n%1\n\n%2",
                   "无法准备以下数据集的传感器回放时间线：\n%1\n\n%2")
                .arg(directory, toQString(error)));
      }
      return;
    }

    dataset_metadata_only_ = false;
    dataset_raw8_ = false;
    if (auto* group = findChild<QGroupBox*>(QStringLiteral("datasetCameraTab")))
      group->setTitle(uiText("Recorded camera frame set", "已记录的四路相机帧集"));
    raw_dataset_ = {};
    ++raw_dataset_generation_;
    dataset_images_ = {};
    for (auto* label : dataset_image_labels_) {
      label->clearImage(uiText("Decoding image…", "正在解码图像……"));
      label->setToolTip(QString());
    }
    dataset_camera_entries_ = std::move(camera_entries);
    dataset_playback_data_ = std::move(playback_data);
    resetDatasetGnssVisualization();
    dataset_frame_count_ = complete_frames;
    dataset_image_export_available_=has_cameras&&complete_frames>0;
    dataset_playback_cursor_ = 0u;
    loaded_dataset_root_ = directory;
    dataset_path_label_->setText(directory);
    dataset_path_label_->setToolTip(directory);
    dataset_summary_label_->setText(
        uiText("Model: %6 | Loaded %1 camera frame sets | IMU %2/%3 | LiDAR %4 | LiDAR IMU %5 | RTK/GNSS %7",
               "机型：%6 | 已加载 %1 组相机帧 | IMU %2/%3 | 雷达 %4 批 | 雷达 IMU %5 | RTK/GNSS %7")
            .arg(dataset_frame_count_).arg(imu0.rows).arg(imu1.rows)
            .arg(lidar.rows).arg(lidar_imu.rows).arg(toQString(identity.model)).arg(dataset_playback_data_.gnss_observations.size()));
    dataset_summary_label_->show();
    dataset_summary_label_->setStyleSheet(QStringLiteral(
        "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
        "border-radius: 6px; padding: 8px 10px; font-weight: 600;"));

    QString details;
    details += QStringLiteral("device_model=%1\nroot=%2\n").arg(toQString(identity.model), directory);
    details += QStringLiteral(
                   "camera frames: cam0=%1 cam1=%2 cam2=%3 cam3=%4\n")
                   .arg(dataset_camera_entries_[0].size())
                   .arg(dataset_camera_entries_[1].size())
                   .arg(dataset_camera_entries_[2].size())
                   .arg(dataset_camera_entries_[3].size());
    details += QStringLiteral("onboard imu0: samples=%1 first=%2 last=%3\n")
                   .arg(imu0.rows)
                   .arg(imu0.first_timestamp_us)
                   .arg(imu0.last_timestamp_us);
    details += QStringLiteral("onboard imu1: samples=%1 first=%2 last=%3\n")
                   .arg(imu1.rows)
                   .arg(imu1.first_timestamp_us)
                   .arg(imu1.last_timestamp_us);
    details += QStringLiteral("lidar points: batches=%1 first=%2 last=%3\n")
                   .arg(lidar.rows)
                   .arg(lidar.first_timestamp_us)
                   .arg(lidar.last_timestamp_us);
    details += QStringLiteral("lidar imu: samples=%1 first=%2 last=%3")
                   .arg(lidar_imu.rows)
                   .arg(lidar_imu.first_timestamp_us)
                   .arg(lidar_imu.last_timestamp_us);
    details += QStringLiteral("\nplayback timeline: events=%1")
                   .arg(activeDatasetTimeline().size());
    dataset_details_->setPlainText(details);

    if (has_cameras && dataset_frame_count_ != 0) {
      const QSignalBlocker blocker(dataset_frame_slider_);
      const int maximum_display_frame = static_cast<int>(std::min<size_t>(
          dataset_frame_count_,
          static_cast<size_t>(std::numeric_limits<int>::max())));
      const int maximum_frame = maximum_display_frame - 1;
      dataset_frame_slider_->setRange(0, maximum_frame);
      dataset_frame_slider_->setValue(0);
      dataset_frame_slider_->setEnabled(true);
      {
        const QSignalBlocker jump_blocker(dataset_frame_jump_spin_);
        dataset_frame_jump_spin_->setRange(1, maximum_display_frame);
        dataset_frame_jump_spin_->setValue(1);
      }
      showDatasetFrame(0);
      seekDatasetPlaybackToTimestamp(
          dataset_camera_entries_[0][0].timestamp_us);
    } else {
      const QSignalBlocker blocker(dataset_frame_slider_);
      dataset_frame_slider_->setRange(0, 0);
      dataset_frame_slider_->setValue(0);
      dataset_frame_slider_->setEnabled(false);
      {
        const QSignalBlocker jump_blocker(dataset_frame_jump_spin_);
        dataset_frame_jump_spin_->setRange(1, 1);
        dataset_frame_jump_spin_->setValue(1);
      }
      dataset_frame_jump_spin_->setEnabled(false);
      dataset_frame_jump_button_->setEnabled(false);
      dataset_frame_label_->setText(uiText("Frame: -", "帧：-"));
      for (auto* image_label : dataset_image_labels_) {
        image_label->clearImage(
            has_cameras
                ? uiText("No camera frames were recorded",
                         "没有录制到相机帧")
                : uiText("No camera data was recorded",
                         "未录制相机数据"));
        image_label->setToolTip(QString());
      }
      dataset_camera_zoom_dialog_->hide();
      resetDatasetPlaybackVisualization();
      dataset_playback_cursor_ = 0u;
      updateDatasetPlaybackPositionLabel();
    }
    dataset_sensor_tabs_->setCurrentIndex(
        dataset_frame_count_ != 0u ? 0 : (hasDatasetImuPlayback() ? 1 :
                                         (hasDatasetLidarPlayback() ? 2 : (!dataset_playback_data_.gnss_observations.empty()?3:0))));
    selectDatasetClock(dataset_sensor_tabs_->currentIndex());
    updateDatasetPlaybackControls();
    appendLog(QStringLiteral(
                  "Recorded dataset loaded: %1 mode=%2 frame_sets=%3")
                  .arg(directory)
                  .arg(has_cameras
                           ? QStringLiteral("full")
                           : (lidar.rows == 0 ? QStringLiteral("imu-only")
                                              : QStringLiteral("no-camera")))
                  .arg(dataset_frame_count_));
    refreshControls();
  }

  void showDatasetFrame(int frame) {
    if (frame < 0 || static_cast<size_t>(frame) >= dataset_frame_count_) return;
    dataset_current_frame_ = frame;
    {
      const QSignalBlocker blocker(dataset_frame_jump_spin_);
      dataset_frame_jump_spin_->setValue(frame + 1);
    }
    if (dataset_raw8_) { showRawDatasetFrame(size_t(frame)); return; }
    prism_viewer::ui::RawDatasetDecoder::Entries entries{};
    for (size_t camera = 0; camera < entries.size(); ++camera)
      entries[camera] = dataset_camera_entries_[camera][frame];
    submitDatasetImages(size_t(frame), std::move(entries));
  }

  void updateJpegDatasetFrameLabels(size_t frame) {
    for (size_t camera = 0; camera < dataset_images_.size(); ++camera) {
      const auto& entry = dataset_camera_entries_[camera][frame];
      dataset_image_labels_[camera]->setToolTip(
          uiText("%1 @ %2 + %3 | actual exposure=%4 us",
                 "%1 @ %2 + %3 | 实际曝光=%4 微秒")
              .arg(entry.absolute_path)
              .arg(entry.byte_offset)
              .arg(entry.byte_size)
              .arg(entry.exposure_us));
    }

    const uint64_t timestamp_us =
        dataset_camera_entries_[0][frame].timestamp_us;
    dataset_frame_label_->setText(
        uiText("Frame %1/%2 | %3 | exposure [%4, %5, %6, %7] us",
               "帧 %1/%2 | %3 | 曝光 [%4, %5, %6, %7] 微秒")
            .arg(frame + 1)
            .arg(dataset_frame_count_)
            .arg(describeDatasetTimestamp(timestamp_us))
            .arg(dataset_camera_entries_[0][frame].exposure_us)
            .arg(dataset_camera_entries_[1][frame].exposure_us)
            .arg(dataset_camera_entries_[2][frame].exposure_us)
            .arg(dataset_camera_entries_[3][frame].exposure_us));
  }

  uint64_t datasetFrameTimestamp(size_t frame) const {
    return dataset_raw8_ ? raw_dataset_.timestamps.at(frame) : dataset_camera_entries_[0].at(frame).timestamp_us;
  }

  void updateRawDatasetFrameLabels(size_t frame) {
    const auto time = raw_dataset_.timestamps.at(frame);
    QStringList samples;
    for (size_t c = 0; c < 4; ++c) {
      const int index = raw_dataset_.display[frame][c];
      if (index >= 0) {
        const auto& e = raw_dataset_.cameras[c][size_t(index)];
        QString sample = uiText("Camera %1: frame %2", "相机 %1：第 %2 帧")
            .arg(c).arg(e.frame_id);
        if (!raw_dataset_.ordinal_only) {
          sample += time == e.timestamp_us
              ? uiText(" (current playback time)", "（当前时刻）")
              : uiText(" (%1 ms earlier)", "（早 %1 毫秒）")
                    .arg(double(time-e.timestamp_us)/1000.0, 0, 'f', 1);
        }
        samples << sample;
        dataset_image_labels_[c]->setToolTip(uiText(
            "Camera %1 · frame %2\nSample time %3\nAge %4 ms (latest real sample, not a synchronized frame set)\nExposure %5 us · gain %6×\nDrops before this frame: %7",
            "相机 %1 · 帧号 %2\n采样时间 %3\n距当前时刻 %4 毫秒（最近真实样本，非同步帧组）\n曝光 %5 微秒 · 增益 %6×\n本帧之前丢帧：%7")
            .arg(c).arg(e.frame_id).arg(describeDatasetTimestamp(e.timestamp_us,e.timing_mode))
            .arg(raw_dataset_.ordinal_only?QStringLiteral("—"):QString::number(double(time-e.timestamp_us)/1000.0,'f',1))
            .arg(e.exposure_us).arg(double(e.gain_x1024)/1024.0, 0, 'f', 2).arg(e.dropped_before));
      } else {
        samples << uiText("Camera %1: no frame", "相机 %1：暂无图像").arg(c);
        dataset_image_labels_[c]->setToolTip(uiText("No current sample", "当前无有效帧"));
      }
    }
    dataset_frame_label_->setText(uiText("Time step %1/%2 | %3\n%4", "时间步 %1/%2 | %3\n%4")
        .arg(frame+1).arg(dataset_frame_count_).arg(raw_dataset_.ordinal_only?
            uiText("Ordinal browsing: missing/mixed timing; no synchronized grouping or timed playback",
                   "按帧序号浏览：存在未知或混合时标，不作为同步帧组，不按时间自动播放"):
            describeDatasetTimestamp(time), samples.join(" · ")));
  }

  void showRawDatasetFrame(size_t frame) {
    prism_viewer::ui::RawDatasetDecoder::Entries entries{};
    unsigned gap_mask = 0;
    for (size_t c=0; c<4; ++c) if (raw_dataset_.display[frame][c]<0) gap_mask |= 1u<<c;
    // Never allow an in-flight image to fill a newly entered recording gap.
    if (gap_mask != raw_dataset_gap_mask_) raw_dataset_min_generation_ = raw_dataset_generation_ + 1;
    raw_dataset_gap_mask_ = gap_mask;
    bool cleared_image = false;
    for (size_t c = 0; c < entries.size(); ++c) {
      const int index = raw_dataset_.display[frame][c];
      if (index >= 0) {
        entries[c] = raw_dataset_.cameras[c][size_t(index)];
        // Keep the last complete image while its replacement decodes. Its
        // metadata is replaced with the image, never with a pending request.
        if (dataset_images_[c].isNull())
          dataset_image_labels_[c]->clearImage(uiText("Decoding image…", "正在解码图像……"));
      } else {
        // A known recording gap must not retain an old image as valid data.
        dataset_images_[c] = {};
        dataset_image_labels_[c]->clearImage(uiText("No current sample / recording gap", "当前无帧／录制缺帧"));
        dataset_image_labels_[c]->setToolTip(uiText("No current sample", "当前无有效帧"));
        cleared_image = true;
      }
    }
    if (cleared_image && dataset_camera_zoom_dialog_->isVisible())
      dataset_camera_zoom_dialog_->setImageSet(dataset_images_, dataset_camera_zoom_dialog_->selectedCamera(), uiText("Recorded camera images", "相机录制图像"), {true, true, true, true});
    submitDatasetImages(frame, std::move(entries));
  }

  void submitDatasetImages(size_t frame, prism_viewer::ui::RawDatasetDecoder::Entries entries) {
    if (!dataset_playback_active_) raw_dataset_min_generation_ = raw_dataset_generation_ + 1;
    if (!raw_dataset_decoder_) raw_dataset_decoder_ = std::make_unique<prism_viewer::ui::RawDatasetDecoder>(
        [this](prism_viewer::ui::RawDatasetDecoder::Result result) {
          post([this, result = std::move(result)] {
            // During playback keep presenting completed frames even if the
            // decoder is slower than the camera. Seeking/reloading still rejects
            // stale results. Metadata always belongs to the completed image.
            if (result.generation < raw_dataset_min_generation_ ||
                result.generation <= raw_dataset_ready_generation_ ||
                result.frame >= dataset_frame_count_ || dataset_metadata_only_) return;
            raw_dataset_ready_generation_ = result.generation;
            ++dataset_presented_frames_;
            dataset_displayed_frame_ = result.frame;
            dataset_images_ = result.images;
            if (dataset_raw8_) updateRawDatasetFrameLabels(result.frame);
            else updateJpegDatasetFrameLabels(result.frame);
            for (size_t c = 0; c < 4; ++c) {
              if (!result.errors[c].isEmpty()) {
                dataset_image_labels_[c]->clearImage(uiText("Image read/decode error: %1", "图像读取／解码错误：%1").arg(result.errors[c]));
                appendLog(QStringLiteral("Dataset camera%1: %2").arg(c).arg(result.errors[c]));
              } else if (!result.images[c].isNull()) dataset_image_labels_[c]->setImage(result.images[c]);
            }
            if (dataset_camera_zoom_dialog_->isVisible()) dataset_camera_zoom_dialog_->setImageSet(dataset_images_, dataset_camera_zoom_dialog_->selectedCamera(), uiText("Recorded camera images", "相机录制图像"), {true, true, true, true});
          });
        });
    raw_dataset_decoder_->submit(++raw_dataset_generation_, std::move(entries), frame, dataset_raw8_);
  }

  static int64_t cameraMonotonicMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
  }

  // UI-only notice state; receive evidence is updated before preview/recording.
  void refreshCameraPresence(int64_t now = cameraMonotonicMs(), bool refresh_zoom = true) {
    using State = prism_viewer::ui::CameraLaneProgress::State;
    const auto lanes = camera_lane_progress_.snapshot(now);
    bool zoom_changed = false;
    for (unsigned c = 0; c < 4; ++c) {
      if (!profile_preview_fault_[c].isEmpty()) continue;
      const bool missing = lanes[c].state == State::Missing;
      const auto message = uiText("Camera %1: no image received", "相机 %1：未收到图像").arg(c);
      if (missing && (!camera_missing_notice_[c] || !frame_labels_[c]->text().contains(message))) {
        const bool newly_missing = !camera_missing_notice_[c];
        camera_missing_notice_[c] = true;
        if (!profile_meta_rows_[c].isEmpty()) setProfileMetaRow(c, message);
        frame_labels_[c]->setStats(message + uiText(
            " · other streams continue", " · 不影响其他路接收"));
        frame_labels_[c]->setStyleSheet(QStringLiteral("color: #b42318;"));
        frame_labels_[c]->setToolTip((lanes[c].declared_absent ? uiText(
            "This validated frame does not contain this camera. ", "当前有效帧未包含这一路图像。") : uiText(
            "No complete image received for at least 5 seconds. ", "至少 5 秒未收到完整图像。")) + uiText(
            "Check camera connection or stream status. Receiver evidence alone does not establish a hardware failure.",
            "请检查相机连接或数据流状态；接收端现象不能单独确定硬件故障。"));
        latest_camera_images_[c] = {};
        latest_camera_full_resolution_[c] = false;
        image_labels_[c]->clearImage(message);
        zoom_changed = true;
        if (newly_missing)
          appendLog(QStringLiteral("Camera%1: no complete image received; other streams continue").arg(c));
      } else if (!missing && camera_missing_notice_[c]) {
        camera_missing_notice_[c] = false;
        frame_labels_[c]->setStats(uiText("Camera %1: receiving again", "相机 %1：已恢复接收").arg(c));
        appendLog(QStringLiteral("Camera%1: image reception recovered").arg(c));
      }
    }
    if (refresh_zoom && zoom_changed && live_camera_zoom_dialog_->isVisible())
      live_camera_zoom_dialog_->setImageSet(latest_camera_images_,
          live_camera_zoom_dialog_->selectedCamera(), uiText("Live preview", "实时预览"),
          latest_camera_full_resolution_);
  }

  void queueCameraTransferDiagnostic(
      const std::optional<prism_viewer::transfer::CameraFrameDiagnostic>& diagnostic,
      bool stalled) {
    const uint64_t generation =
        camera_preview_generation_.load(std::memory_order_acquire);
    const bool has_diagnostic = diagnostic.has_value();
    const auto frame = diagnostic.value_or(prism_viewer::transfer::CameraFrameDiagnostic{});
    post([this, generation, frame, has_diagnostic, stalled]() {
      if (generation != camera_preview_generation_.load(std::memory_order_acquire)) return;
      using State = prism_viewer::transfer::CameraTransferState;
      for (size_t camera = 0; camera < frame_labels_.size(); ++camera) {
        QString detail;
        bool affected = true;
        if (!has_diagnostic) {
          detail = uiText("No complete frame set; shared pipeline/link stalled, camera unknown",
                          "未收到完整帧组；整组采集／传输停滞，无法确定具体相机");
        } else {
          const auto& progress = frame.cameras[camera];
          switch (progress.state) {
            case State::Missing:
              detail = uiText("no image chunks received", "未收到图像分片"); break;
            case State::Partial:
              detail = uiText("incomplete image: %1/%2 bytes", "图像不完整：%1/%2 字节")
                  .arg(progress.received_bytes).arg(progress.expected_bytes); break;
            case State::Invalid:
              detail = uiText("invalid/discontinuous image chunks", "图像分片异常／不连续"); break;
            case State::Complete:
              affected = false;
              detail = frame.metadata_received
                  ? uiText("image complete; waiting for other cameras", "本路图像完整，帧组其他相机未完成")
                  : uiText("image complete; frame metadata missing", "本路图像完整，缺少帧元数据");
              break;
          }
          detail = uiText("Frame %1: %2", "帧 %1：%2").arg(frame.frame_id).arg(detail);
        }
        if (stalled) detail = uiText("Capture stalled — %1", "采集停滞 — %1").arg(detail);
        else detail = uiText("Last discarded frame — %1", "最近丢弃帧 — %1").arg(detail);
        frame_labels_[camera]->setStats(detail);
        frame_labels_[camera]->setStyleSheet(affected
            ? QStringLiteral("color: #b42318;") : QStringLiteral("color: #975a16;"));
        frame_labels_[camera]->setToolTip(uiText(
            "Receiver observations only. Missing data does not by itself prove a physical camera failure. Preview frame skipping is not counted as transfer loss.",
            "仅表示接收端所见，未收到数据不等同于物理相机故障；预览跳帧不计为传输丢帧。"));
      }
      // A discarded frame is transient; a known missing lane is persistent.
      refreshCameraPresence();
    });
  }

  void queueCameraFrameSetStatus(
      uint32_t frame_id, uint64_t received_frame_sets, double received_fps,
      const std::array<size_t, 4>& jpeg_sizes,
      const prism::VideoMeta& metadata) {
    const uint64_t generation =
        camera_preview_generation_.load(std::memory_order_acquire);
    post([this, generation, frame_id, received_frame_sets, received_fps,
          jpeg_sizes, metadata]() {
      if (generation !=
          camera_preview_generation_.load(std::memory_order_acquire)) {
        return;
      }

      // Per-lane transport counters: a missing slot must not inherit the
      // healthy lanes' FPS or frame count. Preview skipping is not RX loss.
      camera_frame_sets_ = received_frame_sets;
      const auto lanes = camera_lane_progress_.snapshot(cameraMonotonicMs());
      refreshCameraPresence();
      const QString preview_frame =
          latest_camera_images_[0].isNull()
              ? QStringLiteral("-")
              : QString::number(latest_camera_frame_id_);
      for (size_t camera = 0; camera < frame_labels_.size(); ++camera) {
        camera_frames_[camera] = lanes[camera].count;
        if (!jpeg_sizes[camera] || camera_missing_notice_[camera] ||
            !profile_preview_fault_[camera].isEmpty()) continue;
        frame_labels_[camera]->setStats(
            uiText("RX frame=%1 fps=%2 preview frame=%3 JPEG=%4 KiB "
                   "exposure=%5 us analog gain=%6",
                   "接收帧=%1 帧率=%2 预览帧=%3 JPEG=%4 KiB "
                   "曝光=%5 微秒 模拟增益=%6")
                .arg(frame_id)
                .arg(lanes[camera].count ? lanes[camera].fps : received_fps, 0, 'f', 2)
                .arg(preview_frame)
                .arg(static_cast<double>(jpeg_sizes[camera]) / 1024.0, 0,
                     'f', 1)
                .arg(metadata.exposure_us[camera])
                .arg(cameraGainText(metadata.analog_gain_x1024[camera],
                                    metadata.valid && camera < metadata.cameras)));
      }
    });
  }

  void enqueueCameraPreview(CameraPreviewJob job) {
    if (!camera_preview_enabled_.load(std::memory_order_acquire)) return;
    const bool b8g2 = job.isB8G2();
    uint8_t expected = 0;
    for (unsigned c=0;c<4;++c) if (!job.jpeg[c].empty()) expected |= uint8_t(1u<<c);
    if (!job.independent_image)
      job.group_key = prism_viewer::ui::PreviewGroupKey{job.frame_id,0,false};
    if (job.group_key) {
      const auto arrival = grouped_preview_mailbox_.arrive(*job.group_key,
          job.generation, job.independent_image ? job.raw_group_mask : expected,
          cameraMonotonicMs(), b8g2 ? expected : 0);
      if (arrival.post) postGroupedPreview(job.generation);
      job.group_token = arrival.token;
      if (!job.group_token) return; // Already retired preview; ACK/recording unchanged.
    }
    {
      std::lock_guard<std::mutex> lock(camera_preview_mutex_);
      /*
       * Preview is deliberately lossy. The USB receive loop has already
       * acknowledged and, when requested, recorded the complete frame set.
       * Keeping stale JPEGs here only lets a temporarily slow Qt renderer
       * consume unbounded memory and makes the whole Viewer appear frozen.
       */
      // Latest-wins keeps presentation latency and CPU bounded. Transport
      // ACK and dataset recording are handled before this lossy queue.
      if(job.independent_image) {
        // A fast camera must not evict another port's slower RAW preview.
        for(auto it=camera_preview_jobs_.begin();it!=camera_preview_jobs_.end();) {
          bool same_camera=false;
          for(size_t c=0;c<4;c++)same_camera|=!job.jpeg[c].empty()&&!it->jpeg[c].empty();
          if(same_camera||!it->independent_image) {
            for(size_t c=0;c<4;c++)if(!it->jpeg[c].empty())
              traceProfilePreview("queue_replace",it->generation,c,it->frame_id,it->received_frame_sets);
            it=camera_preview_jobs_.erase(it);
          }
          else ++it;
        }
      } else camera_preview_jobs_.clear();
      camera_preview_jobs_.push_back(std::move(job));
    }
    camera_preview_wakeup_.notify_one();
    if (b8g2) b8g2_preview_wakeup_.notify_one();
  }

  void publishDecodedCameraPreview(DecodedCameraPreviewJob decoded) {
    if (decoded.group_token) {
      for (unsigned c=0;c<4;++c) {
        if (decoded.images[c].isNull()) continue;
        // Hint enrollment is not validation. Only the decoder's CRC-validated
        // common-trigger metadata can complete a RAW display group.
        if (decoded.group_key && decoded.group_key->common_trigger &&
            (!decoded.is_raw[c] || !decoded.metadata[c] || decoded.metadata[c]->timing_mode!=4 ||
             decoded.metadata[c]->timestamp_us!=decoded.group_key->timestamp ||
             decoded.metadata[c]->trigger_sequence!=decoded.group_key->group_id)) continue;
        auto lane = decoded;
        for (unsigned other=0;other<4;++other) if (other!=c) lane.images[other]={};
        if (grouped_preview_mailbox_.publish(decoded.group_token,decoded.generation,c,std::move(lane)))
          postGroupedPreview(decoded.generation);
      }
      return;
    }
    if (decoded.independent_image) {
      const auto generation = decoded.generation;
      for (size_t camera=0;camera<decoded.images.size();++camera) {
        if (decoded.images[camera].isNull()) continue;
        auto lane = decoded; // QImage shares pixels; no full-resolution copy.
        for (size_t other=0;other<lane.images.size();++other)
          if (other != camera) lane.images[other] = {};
        const auto result = independent_preview_mailbox_.publish(
            camera, decoded.received_frame_sets, generation, std::move(lane));
        if (!result.accepted || result.replaced)
          traceProfilePreview(result.accepted?"ui_coalesce":"stale_decode",
              generation,camera,decoded.frame_id,decoded.received_frame_sets);
        if (result.post) post([this,generation]() {
          auto batch = independent_preview_mailbox_.take(generation);
          for (auto& frame : batch)
            if (frame) applyDecodedCameraPreview(std::move(*frame));
        });
      }
      return;
    }
    std::vector<DecodedCameraPreviewJob> ready;
    {
      std::lock_guard<std::mutex> lock(camera_preview_mutex_);
      if (decoded.generation !=
          camera_preview_generation_.load(std::memory_order_acquire)) {
        return;
      }
      camera_preview_completed_.emplace(
          decoded.received_frame_sets, std::move(decoded));
      while (!camera_preview_completed_.empty()) {
        auto next = camera_preview_completed_.begin();
        if (next->first < camera_preview_next_sequence_) {
          camera_preview_completed_.erase(next);
          continue;
        }
        /*
         * A bounded preview queue may intentionally skip obsolete frames.
         * Advance across such a gap instead of waiting forever for a preview
         * frame that was already discarded.
         */
        camera_preview_next_sequence_ = next->first;
        ready.push_back(std::move(next->second));
        camera_preview_completed_.erase(next);
        ++camera_preview_next_sequence_;
      }
    }

    for (auto& frame : ready) {
      if (!frame.decode_ok) {
        appendLog(QStringLiteral(
                      "Preview decode skipped for complete four-camera frame "
                      "set %1 (camera %2 JPEG decode failed); transport data "
                      "was already received and acknowledged")
                      .arg(frame.frame_id)
                      .arg(frame.failed_camera));

      }

      if (camera_preview_ui_posts_pending_.load(std::memory_order_acquire) >=
          kMaximumQueuedPreviewFrameSets) {
        continue;
      }
      camera_preview_ui_posts_pending_.fetch_add(1,
                                                 std::memory_order_acq_rel);
      post([this, frame = std::move(frame)]() mutable {
        applyDecodedCameraPreview(std::move(frame));
        camera_preview_ui_posts_pending_.fetch_sub(1, std::memory_order_acq_rel);
      });
    }
  }

  // UI thread only. Independent images touch only their own pane.
  void resetGroupedPreview(uint64_t generation) {
    grouped_preview_mailbox_.reset(generation);
  }

  void postGroupedPreview(uint64_t generation) {
    post([this,generation]() {
      if (generation != camera_preview_generation_.load(std::memory_order_acquire)) return;
      auto delivery = grouped_preview_mailbox_.take(generation);
      // Display scheduling remains bounded, but does not create a cumulative
      // warning banner/log. Per-camera absence and real transport/recording
      // errors use their separate, unchanged reporting paths.
      // Both panes and the separate zoom dialog get one paint opportunity,
      // after every ready member of THIS group has been applied. Never fill a
      // missing member using a different group's newly decoded image.
      const bool page_updates = camera_page_->updatesEnabled();
      const bool zoom_updates = live_camera_zoom_dialog_->updatesEnabled();
      camera_page_->setUpdatesEnabled(false);
      live_camera_zoom_dialog_->setUpdatesEnabled(false);
      refreshCameraPresence(cameraMonotonicMs(), false);
      for (auto& frame : delivery.frames)
        if (frame) applyDecodedCameraPreview(std::move(*frame), false);
      // Disabling paints alone does not defer pixmap conversion or layout.
      // Commit every lane first, then update the enlarged view exactly once.
      refreshLiveCameraZoom();
      camera_page_->setUpdatesEnabled(page_updates);
      live_camera_zoom_dialog_->setUpdatesEnabled(zoom_updates);
      if (grouped_preview_mailbox_.presented(generation)) postGroupedPreview(generation);
    });
  }

  void refreshLiveCameraZoom() {
    if (live_camera_zoom_dialog_->isVisible()) {
      live_camera_zoom_dialog_->setImageSet(
          latest_camera_images_, live_camera_zoom_dialog_->selectedCamera(),
          uiText("Live frame %1", "实时帧 %1").arg(latest_camera_frame_id_),
          latest_camera_full_resolution_);
    }
  }

  void setProfileMetaRow(unsigned camera, const QString& value) {
    profile_meta_rows_[camera] = value;
    if (!profile_meta_timer_->isActive()) profile_meta_timer_->start();
  }

  void applyDecodedCameraPreview(DecodedCameraPreviewJob frame, bool refresh_shared_views = true) {
        if (frame.generation != camera_preview_generation_.load(std::memory_order_acquire)) return;
        if (refresh_shared_views) refreshCameraPresence();
        const auto lanes = camera_lane_progress_.snapshot(cameraMonotonicMs());
        std::array<bool,4> changed{};
          for(size_t c=0;c<frame.images.size();c++) {
            // A delayed decode cannot restore an image from before absence.
            // Only fresh received images can clear the per-lane notice.
            if(profile_preview_fault_[c].isEmpty()&&!camera_missing_notice_[c]&&
               frame.received_frame_sets>=lanes[c].minimum_preview_sequence&&
               !frame.images[c].isNull()&&frame.received_frame_sets>profile_preview_latest_sequence_[c]) {
              profile_preview_latest_sequence_[c]=frame.received_frame_sets;
              const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now().time_since_epoch()).count();
              if(profile_preview_rendered_[c])
                profile_preview_max_gap_ms_[c]=std::max<int64_t>(profile_preview_max_gap_ms_[c],ms-profile_preview_last_ms_[c]);
              else profile_preview_first_ms_[c]=ms;
              profile_preview_last_ms_[c]=ms;
              ++profile_preview_rendered_[c];
              traceProfilePreview("render",frame.generation,c,frame.frame_id,frame.received_frame_sets);
              latest_camera_images_[c]=std::move(frame.images[c]);
              latest_camera_full_resolution_[c]=frame.full_resolution[c];
              changed[c]=true;
            }
          }
        // Display the shared group ID, not the last camera's USB transfer ID.
        // Transport/ACK identity remains frame.frame_id on the receive path.
        latest_camera_frame_id_ = frame.group_key ? frame.group_key->group_id : frame.frame_id;
        for (size_t camera = 0; camera < latest_camera_images_.size();
             ++camera) {
          if (!changed[camera]) continue;
          if(!frame.stats[camera].isEmpty()) {
            QString detail=frame.stats[camera];
            if(frame.independent_image) {
              const QString metadata=profileFrameText(frame.metadata[camera]);
              detail+=QStringLiteral(" · ")+metadata;
              setProfileMetaRow(camera, metadata);
            }
            frame_labels_[camera]->setStats(detail);
          }
          if(!profile_preview_fault_[camera].isEmpty())image_labels_[camera]->clearImage(profile_preview_fault_[camera]);
          else image_labels_[camera]->setImage(latest_camera_images_[camera]);
        }
        if (refresh_shared_views) refreshLiveCameraZoom();
  }

  void cameraPreviewWorkerMain(bool b8g2_only) {
    auto& wakeup = b8g2_only ? b8g2_preview_wakeup_ : camera_preview_wakeup_;
    for (;;) {
      CameraPreviewJob job;
      {
        std::unique_lock<std::mutex> lock(camera_preview_mutex_);
        wakeup.wait(lock, [this, b8g2_only]() {
          return camera_preview_stop_ || (!camera_preview_jobs_.empty() &&
              (!b8g2_only || camera_preview_jobs_.front().isB8G2()));
        });
        if (camera_preview_stop_) return;
        job = std::move(camera_preview_jobs_.front());
        camera_preview_jobs_.pop_front();
      }

      DecodedCameraPreviewJob decoded;
      decoded.group_key = job.group_key;
      decoded.group_token = job.group_token;
      decoded.stats=job.stats;
      decoded.independent_image = job.independent_image;
      decoded.frame_id = job.frame_id;
      decoded.received_frame_sets = job.received_frame_sets;
      decoded.generation = job.generation;
      if (!job.independent_image && !job.group_token &&
          camera_preview_ui_posts_pending_.load(std::memory_order_acquire) >=
          kMaximumQueuedPreviewFrameSets) {
        continue;
      }
      for (size_t camera = 0; camera < decoded.images.size(); ++camera) {
        if (job.jpeg[camera].empty()) continue;
        // Selection may have changed while this frame was queued. Decide at
        // decode time, and carry the result to the UI so an in-flight thumbnail
        // cannot be stretched into a full-resolution view after a click.
        const bool full_resolution =
            live_camera_zoom_visible_.load(std::memory_order_acquire) &&
            static_cast<int>(camera) ==
                live_camera_zoom_camera_.load(std::memory_order_acquire);
        const QSize maximum_size = full_resolution ? QSize() : job.maximum_preview_size;
        const auto decode_start=std::chrono::steady_clock::now();
        try {
        if(prism_viewer::common::isRaw8Format(job.formats[camera])) {
          prism_viewer::ProfileFrameMetadata metadata;
          decoded.images[camera]=prism_viewer::ui::decodeRawPreview(job.jpeg[camera],
              maximum_size,camera,job.formats[camera],&metadata);
          decoded.metadata[camera]=metadata;
          decoded.is_raw[camera]=true;
        }
        else {
          const auto& jpeg=job.jpeg[camera];
          decoded.images[camera] = decodePreviewJpeg(jpeg, maximum_size);
          if(job.independent_image)
            decoded.metadata[camera]=prism_viewer::profileJpegMetadata(jpeg.data(),jpeg.size(),jpeg.size(),camera);
        }
        decoded.full_resolution[camera] = full_resolution && !decoded.images[camera].isNull();
        } catch(const std::exception& e) {
          appendLog(QStringLiteral("RAW preview rejected: %1").arg(QString::fromUtf8(e.what())));
        }
        if (decoded.images[camera].isNull()) {
          decoded.decode_ok = false;
          decoded.failed_camera = camera;
        }
        if(job.independent_image)
          traceProfilePreview(decoded.images[camera].isNull()?"decode_error":"decode",
              job.generation,camera,job.frame_id,job.received_frame_sets,
              std::chrono::duration_cast<std::chrono::microseconds>(
                  std::chrono::steady_clock::now()-decode_start).count());
      }
      publishDecodedCameraPreview(std::move(decoded));
    }
  }

  void stopCameraPreviewWorker() {
    {
      std::lock_guard<std::mutex> lock(camera_preview_mutex_);
      camera_preview_stop_ = true;
      camera_preview_jobs_.clear();
      camera_preview_completed_.clear();
    }
    camera_preview_wakeup_.notify_all();
    b8g2_preview_wakeup_.notify_all();
    for (auto& worker : camera_preview_workers_) {
      if (worker.joinable()) worker.join();
    }
  }

  void processFrameSet(
      uint32_t frame_id,
      uint64_t timestamp_us,
      uint64_t received_frame_sets,
      const prism::VideoMeta& metadata,
      std::array<std::vector<uint8_t>, 4> jpeg_set) {
    dataset_recorder_.appendFrameSet(
        frame_id, timestamp_us, metadata, jpeg_set);

    if (!camera_preview_enabled_.load(std::memory_order_acquire)) return;

    CameraPreviewJob preview;
    preview.frame_id = frame_id;
    preview.received_frame_sets = received_frame_sets;
    preview.generation =
        camera_preview_generation_.load(std::memory_order_acquire);
    preview.maximum_preview_size = QSize(
        camera_preview_width_.load(std::memory_order_acquire),
        camera_preview_height_.load(std::memory_order_acquire));
    preview.jpeg = std::move(jpeg_set);
    enqueueCameraPreview(std::move(preview));
  }

  void updateMeta(const prism::VideoMeta& meta) {
    post([this, meta]() {
      QString text;
      text += QStringLiteral("valid=%1 cameras=%2\n")
                  .arg(meta.valid ? 1 : 0)
                  .arg(meta.cameras);
      text += QStringLiteral("host_frame_id=%1 carrier_frame_id=%2\n")
                  .arg(meta.host_frame_id)
                  .arg(meta.carrier_frame_id);
      text += QStringLiteral("carrier_width_bytes=%1 image_height_per_camera=%2 meta_row_bytes=%3\n")
                  .arg(meta.carrier_width_bytes)
                  .arg(meta.image_height_per_camera)
                  .arg(meta.meta_row_bytes);
      text += QStringLiteral("trigger_time_ns=%1\n")
                  .arg(meta.trigger_time_ns);
      for (int i = 0; i < 4; ++i) {
        text += uiText("camera%1 actual exposure=%2 us analog gain=%3\n",
                       "相机%1 实际曝光=%2 微秒 模拟增益=%3\n")
                    .arg(i)
                    .arg(meta.exposure_us[i])
                    .arg(cameraGainText(meta.analog_gain_x1024[i],
                                        meta.valid && i < meta.cameras));
      }
      text += QStringLiteral("meta_crc32=0x%1\n")
                  .arg(meta.meta_crc32, 8, 16, QLatin1Char('0'));
      meta_text_->setPlainText(text);
    });
  }

  void queueImuUiUpdate(const prism::ImuSample& sample,
                        uint64_t received_count,
                        double sample_rate_hz,
                        uint64_t fsync_event_count,
                        uint64_t last_fsync_sample_us,
                        bool last_fsync_delay_valid,
                        double receive_rate_hz,
                        uint64_t sequence_faults,
                        uint64_t clock_faults,
                        uint64_t interval_min_us,
                        uint64_t interval_max_us,
                        bool rate_pps_anchored) {
    const int sensor = static_cast<int>(sample.sensor_id);
    if (sensor < 0 || sensor >= 2) return;

    ImuUiSnapshot snapshot;
    snapshot.sample = sample;
    snapshot.received_count = received_count;
    snapshot.sample_rate_hz = sample_rate_hz;
    snapshot.receive_rate_hz = receive_rate_hz;
    snapshot.sequence_faults = sequence_faults;
    snapshot.clock_faults = clock_faults;
    snapshot.interval_min_us = interval_min_us;
    snapshot.interval_max_us = interval_max_us;
    snapshot.rate_pps_anchored = rate_pps_anchored;
    snapshot.fsync_event_count = fsync_event_count;
    snapshot.last_fsync_sample_us = last_fsync_sample_us;
    snapshot.last_fsync_delay_valid = last_fsync_delay_valid;
    std::lock_guard<std::mutex> lock(imu_ui_mutex_);
    pending_imu_ui_[sensor] = std::move(snapshot);
    pending_imu_ui_dirty_[sensor] = true;
  }

  void updateImuTableUnitHeaders() {
    if (imu_table_ == nullptr) return;
    const QString acceleration_unit = accelerationUnitText(acceleration_unit_);
    const QString angular_velocity_unit =
        angularVelocityUnitText(angular_velocity_unit_);
    const QString temperature_unit = temperatureUnitText(temperature_unit_);
    imu_table_->setHorizontalHeaderLabels({
        QStringLiteral("IMU"),
        uiText("Samples", "样本数"),
        QStringLiteral("Hz"),
        uiText("Timestamp", "时间戳"),
        QStringLiteral("Ax ") + acceleration_unit,
        QStringLiteral("Ay ") + acceleration_unit,
        QStringLiteral("Az ") + acceleration_unit,
        QStringLiteral("Gx ") + angular_velocity_unit,
        QStringLiteral("Gy ") + angular_velocity_unit,
        QStringLiteral("Gz ") + angular_velocity_unit,
        uiText("Temp %1", "温度 %1").arg(temperature_unit),
        QStringLiteral("FSYNC"),
        uiText("Flags", "标志"),
    });
    imu_table_->horizontalHeaderItem(2)->setToolTip(uiText(
        "Measured between validated device PPS anchors when available; otherwise estimated from continuous device sample intervals. Not the configured rate.",
        "优先以有效设备PPS锚点间样本数实测，否则按连续设备样本间隔估算；不是配置值。"));
  }

  void queueImuPlotSample(
      const prism::ImuSample& sample,
      std::chrono::steady_clock::time_point received_at) {
    if (!imu_ui_enabled_.load(std::memory_order_acquire) ||
        sample.sensor_id >= pending_imu_plot_samples_.size()) {
      return;
    }
    std::lock_guard<std::mutex> lock(imu_ui_mutex_);
    auto& samples = pending_imu_plot_samples_[sample.sensor_id];
    if (samples.size() >= kMaximumPendingImuPlotSamples) {
      samples.pop_front();
    }
    samples.push_back({sample, received_at});
  }

  void updateImuMeasurementCells(const prism::ImuSample& sample) {
    const int sensor = static_cast<int>(sample.sensor_id);
    if (sensor < 0 || sensor >= imu_table_->rowCount()) return;
    for (size_t axis = 0; axis < 3; ++axis) {
      const double acceleration = convertAcceleration(
          static_cast<double>(sample.accel_mg[axis]),
          AccelerationUnit::MilliGravity, acceleration_unit_);
      imu_table_->item(sensor, 4 + static_cast<int>(axis))
          ->setText(QString::number(
              acceleration, 'f',
              accelerationDisplayPrecision(acceleration_unit_)));
      const double angular_velocity = convertAngularVelocity(
          static_cast<double>(sample.gyro_mdps[axis]),
          AngularVelocityUnit::MilliDegreesPerSecond,
          angular_velocity_unit_);
      imu_table_->item(sensor, 7 + static_cast<int>(axis))
          ->setText(QString::number(
              angular_velocity, 'f',
              angularVelocityDisplayPrecision(angular_velocity_unit_)));
    }
    imu_table_->item(sensor, 10)->setText(QString::number(
        convertTemperature(static_cast<double>(sample.temp_milli_c),
                           TemperatureUnit::MilliCelsius, temperature_unit_),
        'f', temperatureDisplayPrecision(temperature_unit_)));
  }

  void applyImuUiSnapshot(const ImuUiSnapshot& snapshot) {
      const prism::ImuSample& sample = snapshot.sample;
      const int sensor = static_cast<int>(sample.sensor_id);
      const uint64_t received_count = snapshot.received_count;
      const double sample_rate_hz = snapshot.sample_rate_hz;
      const uint64_t fsync_event_count = snapshot.fsync_event_count;
      const uint64_t last_fsync_sample_us =
          snapshot.last_fsync_sample_us;
      const bool last_fsync_delay_valid =
          snapshot.last_fsync_delay_valid;
      imu_samples_[sensor] = received_count;
      imu_table_->item(sensor, 1)->setText(QString::number(imu_samples_[sensor]));
      imu_table_->item(sensor, 2)->setText(sample_rate_hz > 0
          ? QString::number(sample_rate_hz, 'f', 1) : QStringLiteral("—"));
      imu_table_->item(sensor, 2)->setToolTip(uiText(
          "%1; sequence/gap faults: %2; timestamp faults: %3 (since capture start)",
          "%1；序号／缺样异常：%2；时间戳异常：%3（本次采集累计）")
          .arg(snapshot.rate_pps_anchored?uiText("Device PPS sample count","设备PPS间样本计数"):
              uiText("Sample-interval estimate","样本间隔估算"))
          .arg(snapshot.sequence_faults).arg(snapshot.clock_faults));
      const bool timestamp_synced = sample.timestamp_synced;
      QString timestamp_text;
      if (timestamp_synced) {
        timestamp_text = QDateTime::fromMSecsSinceEpoch(
                             static_cast<qint64>(sample.timestamp_us / 1000u))
                             .toUTC()
                             .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz 'UTC'"));
      } else {
        timestamp_text = uiText("%1 us (unsynced)", "%1 us（未同步）")
                             .arg(sample.timestamp_us);
      }
      imu_table_->item(sensor, 3)->setText(timestamp_text);
      imu_table_->item(sensor, 3)->setToolTip(
          QStringLiteral("raw timestamp: %1 us").arg(sample.timestamp_us));
      updateImuMeasurementCells(sample);
      if (fsync_event_count == 0) {
        imu_table_->item(sensor, 11)->setText(uiText("waiting", "等待中"));
      } else {
        imu_table_->item(sensor, 11)->setText(
            QStringLiteral("#%1 UTC=%2 us %3")
                .arg(fsync_event_count)
                .arg(last_fsync_sample_us)
                .arg(last_fsync_delay_valid ? uiText("valid", "有效")
                                            : uiText("delay invalid", "延迟无效")));
        imu_table_->item(sensor, 11)->setToolTip(
            QStringLiteral("tagged sample UTC: %1 us").arg(last_fsync_sample_us));
      }
      if (fsync_event_count != imu_fsync_events_[sensor]) {
        imu_fsync_events_[sensor] = fsync_event_count;
        appendLogLine(
            QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz ")) +
            QStringLiteral("IMU%1 FSYNC #%2 tagged_sample_utc=%3 us "
                           "delay=%4 sample_hz=%5 rx_hz=%6 interval_us=%7..%8 sequence_faults=%9 clock_faults=%10 pps_rate=%11")
                .arg(sensor)
                .arg(fsync_event_count)
                .arg(last_fsync_sample_us)
                .arg(last_fsync_delay_valid ? QStringLiteral("valid")
                                            : QStringLiteral("invalid"))
                .arg(sample_rate_hz,0,'f',2).arg(snapshot.receive_rate_hz,0,'f',2)
                .arg(snapshot.interval_min_us).arg(snapshot.interval_max_us)
                .arg(snapshot.sequence_faults).arg(snapshot.clock_faults).arg(snapshot.rate_pps_anchored));
      }
      imu_table_->item(sensor, 12)->setText(
          QStringLiteral("0x%1").arg(sample.flags, 4, 16, QLatin1Char('0')));
  }

  void refreshLatestImuTableValues() {
    std::array<ImuUiSnapshot, 2> snapshots;
    std::array<bool, 2> valid{};
    {
      std::lock_guard<std::mutex> lock(imu_ui_mutex_);
      snapshots = pending_imu_ui_;
      for (size_t sensor = 0; sensor < snapshots.size(); ++sensor) {
        valid[sensor] = snapshots[sensor].received_count != 0;
      }
    }
    if (!valid[0] && !valid[1]) return;

    imu_table_->setUpdatesEnabled(false);
    for (size_t sensor = 0; sensor < snapshots.size(); ++sensor) {
      if (valid[sensor]) updateImuMeasurementCells(snapshots[sensor].sample);
    }
    imu_table_->setUpdatesEnabled(true);
    imu_table_->viewport()->update();
  }

  void flushPendingImuUiUpdates() {
    if (!imu_ui_enabled_.load(std::memory_order_acquire)) return;

    std::array<ImuUiSnapshot, 2> snapshots;
    std::array<bool, 2> dirty{};
    std::array<std::deque<PendingImuPlotSample>, 2> plot_samples;
    {
      std::lock_guard<std::mutex> lock(imu_ui_mutex_);
      snapshots = pending_imu_ui_;
      dirty = pending_imu_ui_dirty_;
      pending_imu_ui_dirty_.fill(false);
      for (size_t sensor = 0; sensor < plot_samples.size(); ++sensor) {
        plot_samples[sensor].swap(pending_imu_plot_samples_[sensor]);
      }
    }
    if (!dirty[0] && !dirty[1] && plot_samples[0].empty() &&
        plot_samples[1].empty()) {
      return;
    }

    if (dirty[0] || dirty[1]) {
      imu_table_->setUpdatesEnabled(false);
      for (size_t sensor = 0; sensor < dirty.size(); ++sensor) {
        if (dirty[sensor]) applyImuUiSnapshot(snapshots[sensor]);
      }
      imu_table_->setUpdatesEnabled(true);
      imu_table_->viewport()->update();
    }
    for (const auto& sensor_samples : plot_samples) {
      for (const auto& pending : sensor_samples) {
        imu_plot_->appendSample(pending.sample, pending.received_at);
      }
    }
  }

  void updateImuTimestampAlarm(int sensor, bool active, const QString& detail) {
    post([this, sensor, active, detail]() {
      if (sensor < 0 || sensor >= static_cast<int>(imu_timestamp_alarm_.size())) return;
      if (imu_timestamp_alarm_[sensor] == active) return;

      imu_timestamp_alarm_[sensor] = active;
      imu_timestamp_alarm_detail_[sensor] = active ? detail : QString();
      auto* timestamp_item = imu_table_->item(sensor, 3);
      if (active) {
        timestamp_item->setBackground(QColor(QStringLiteral("#fee4e2")));
        timestamp_item->setForeground(QColor(QStringLiteral("#b42318")));
      } else {
        timestamp_item->setBackground(QBrush());
        timestamp_item->setForeground(QBrush());
      }

      QStringList active_alarms;
      for (size_t i = 0; i < imu_timestamp_alarm_.size(); ++i) {
        if (imu_timestamp_alarm_[i]) {
          active_alarms.push_back(QStringLiteral("IMU%1: %2")
                                      .arg(i)
                                      .arg(imu_timestamp_alarm_detail_[i]));
        }
      }
      if (active_alarms.empty()) {
        imu_alarm_label_->setText(
            uiText("Timestamp interval: OK", "时间戳间隔：正常"));
        imu_alarm_label_->setStyleSheet(QStringLiteral(
            "background: #ecfdf3; color: #027a48; border: 1px solid #abefc6;"
            "border-radius: 5px; padding: 4px 8px; font-weight: 600;"));
      } else {
        imu_alarm_label_->setText(uiText("TIMESTAMP ALARM | ", "时间戳告警 | ") +
                                  active_alarms.join(QStringLiteral(" | ")));
        imu_alarm_label_->setStyleSheet(QStringLiteral(
            "background: #fee4e2; color: #b42318; border: 1px solid #fda29b;"
            "border-radius: 5px; padding: 4px 8px; font-weight: 700;"));
      }

      appendLogLine(
          QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz ")) +
          (active ? QStringLiteral("ALARM: IMU%1 timestamp interval %2").arg(sensor).arg(detail)
                  : QStringLiteral("RECOVERED: IMU%1 timestamp interval stable").arg(sensor)));
    });
  }

  double elapsedSeconds() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time_).count();
  }

  void workerMain() {
    const bool profile_preview=profilePreviewEnabled();
    bool video_started = false;
    bool aggregate_stream_start_attempted = false;
    bool aggregate_stream_stop_attempted = false;
    bool camera_progress_stalled = false;
    try {
      auto model = capture_model_.load();
      const auto capture_product = prism_viewer::captureProduct(model);
      if (!client_.isOpen()) {
        throw std::runtime_error("device is not open");
      }

      // The USB connection only proves that Viewer can reach the RK agent.
      // DeviceInfo is the status interface; heartbeat contains RK time only.
      bool sensor_board_link_ready = false;
      std::optional<prism::DeviceInfo> capture_device_info;
      std::optional<std::chrono::steady_clock::time_point>
          capture_device_info_at;
      while (!stop_requested_ && !sensor_board_link_ready) {
        processPendingCameraExposureOperation();
        try {
          const auto status =
              withClientIo([this]() { return readDeviceInfo(client_); });
          const auto& info = status.info;
          capture_device_info = info;
          capture_device_info_at = std::chrono::steady_clock::now();
          updateDeviceInfo(info, status.time_sync_provider);
          sensor_board_link_ready = info.sensor_board_online;
          if (sensor_board_link_ready) {
            model = prism_viewer::refresh413Model(model, info.device_model);
            capture_model_.store(model);
          }
          if(!profile_preview) {
            updateGnssTimingStatus(withClientIo(
                [this]() { return client_.gnssTimingStatus(); }));
            withClientIo([this]() { queryGnssReceptionStatus(); });
          }
        } catch (const std::exception&) {
        }
        if (!stop_requested_ && !sensor_board_link_ready) {
          std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
      }

      if (!sensor_board_link_ready) {
        appendLog(QStringLiteral(
            "Capture cancelled while waiting for the RK/sensor-board link"));
        updateStatus(uiText("Capture not started: waiting was cancelled",
                            "未开始采集：已取消等待 RK 与 sensor-board 连接"));
        cancelPendingCameraExposureOperation(
            uiText("Capture stopped before the exposure request was processed",
                   "采集已停止，曝光请求尚未执行"));
        worker_running_ = false;
        post([this]() { refreshControls(); });
        return;
      }

      appendLog(QStringLiteral(
          "RK/sensor-board link is online; starting camera and IMU streams"));
      updateStatus(uiText("RK/sensor-board link online; starting capture",
                          "RK 与 sensor-board 已连接，正在开始采集"));

      /*
       * Start the acquisition session once. A fixed-model board may report
       * zero active cameras while still acquiring IMU. Transport/start errors
       * still abort; an absent physical camera is not such an error.
       * Legacy/mixed capture uses the saved FPS. Strict 415RSV0 uses the
       * development 2 FPS path without changing persistent settings.
       */
      appendLog(QStringLiteral("Capture START options=%1 (%2)")
                    .arg(prism_viewer::captureOptions(capture_product))
                    .arg(QString::fromLatin1(prism::deviceModelName(model)) +
                         (capture_product == prism_viewer::CaptureProduct::Strict415RSV0
                              ? QStringLiteral(", 2 FPS") : QStringLiteral(", saved FPS"))));
      aggregate_stream_start_attempted = true;
      const auto status = withClientIo(
          [this, capture_product]() {
            return prism_viewer::startProductCapture(client_, capture_product);
          });
      video_started = true;
      camera_lane_progress_.start(cameraMonotonicMs());
      if (!status.enabled)
        appendLog(QStringLiteral("No camera pipeline active; continuing IMU and selected auxiliary streams"));
      if(profile_preview)appendLog(QStringLiteral("Profile video started: per-camera native dimensions and measured FPS are shown with each image"));
      else appendLog(QStringLiteral("Video started cameras=%1 fps=%2 size=%3x%4")
                    .arg(status.cameras)
                    .arg(status.fps)
                    .arg(status.width)
                    .arg(status.height));

      prism_viewer::transfer::CameraFrameAssembler camera_assembler;
      prism::capture::ProfileImageAssembler profile_assembler;
      prism_viewer::CaptureCredits profile_credits;
      std::array<uint64_t,4> profile_counts{};
      std::array<std::chrono::steady_clock::time_point,4> profile_first{};
      std::deque<std::chrono::steady_clock::time_point>
          camera_rate_samples;
      uint64_t received_camera_frame_sets = 0;
      auto last_completed_camera_frame_set_at =
          std::chrono::steady_clock::now();
      auto last_usb_frame_at = last_completed_camera_frame_set_at;
      auto last_video_chunk_at = last_completed_camera_frame_set_at;
      std::optional<uint32_t> last_completed_camera_frame_id;
      std::optional<uint32_t> last_video_chunk_frame_id;
      uint64_t received_video_chunks = 0;
      uint64_t discarded_incomplete_camera_frame_sets = 0;
      std::chrono::steady_clock::time_point next_camera_status_post;
      auto handleCompletedCameraFrame =
          [this, &camera_rate_samples, &received_camera_frame_sets,
           &last_completed_camera_frame_set_at,
           &last_completed_camera_frame_id, &next_camera_status_post,
           &camera_progress_stalled](
              prism_viewer::transfer::CameraFrameSet completed, bool acknowledge = true) {
            const auto received_at = std::chrono::steady_clock::now();
            last_completed_camera_frame_set_at = received_at;
            camera_progress_stalled = false;
            last_completed_camera_frame_id = completed.frame_id;
            camera_rate_samples.push_back(received_at);
            while (camera_rate_samples.size() > 2 &&
                   received_at - camera_rate_samples.front() >
                       kCameraRateWindow) {
              camera_rate_samples.pop_front();
            }
            const double camera_elapsed =
                camera_rate_samples.size() > 1
                    ? std::chrono::duration<double>(
                          camera_rate_samples.back() -
                          camera_rate_samples.front())
                          .count()
                    : 0.0;
            const double received_camera_fps =
                camera_elapsed > 0.0
                    ? static_cast<double>(camera_rate_samples.size() - 1) /
                          camera_elapsed
                    : 0.0;
            ++received_camera_frame_sets;
            camera_lane_progress_.receive(completed.camera_mask,
                received_camera_frame_sets, cameraMonotonicMs(),
                acknowledge && completed.metadata.valid && completed.metadata.cameras == 4);

            /*
             * Return flow-control credit once the JPEGs advertised by this
             * frame's exact metadata are available in memory.
             */
            if (acknowledge) withClientIo([this, &completed]() {
              client_.sendVideoAck(completed.frame_id);
            });
            if (received_at >= next_camera_status_post) {
              next_camera_status_post =
                  received_at + kCameraStatusUiPeriod;
              std::array<size_t, 4> jpeg_sizes{};
              for (size_t camera = 0; camera < jpeg_sizes.size(); ++camera) {
                jpeg_sizes[camera] = completed.jpeg[camera].size();
              }
              queueCameraFrameSetStatus(
                  completed.frame_id, received_camera_frame_sets,
                  received_camera_fps, jpeg_sizes,
                  completed.metadata);
            }
            processFrameSet(
                completed.frame_id, completed.timestamp_us,
                received_camera_frame_sets, completed.metadata,
                std::move(completed.jpeg));
          };
      std::array<std::chrono::steady_clock::time_point, 2> last_imu_post{};
      last_imu_post.fill(std::chrono::steady_clock::now());
      std::array<std::chrono::steady_clock::time_point, 2>
          last_imu_plot_post{};
      last_imu_plot_post.fill(std::chrono::steady_clock::now());
      auto next_metadata_ui_update = std::chrono::steady_clock::now();
      std::array<SampleRateTracker, 2> imu_rate_samples;
      std::array<prism_viewer::ui::ImuSampleRate, 2> imu_device_rates;
      std::array<std::chrono::steady_clock::time_point,2> last_imu_rate_trace{};
      std::array<uint64_t, 2> received_imu_samples{};
      std::array<uint64_t, 2> received_fsync_events{};
      std::array<uint64_t, 2> last_fsync_sample_us{};
      std::array<bool, 2> last_fsync_delay_valid{};
      struct TimestampCheck {
        bool initialized = false;
        bool alarm = false;
        bool last_timestamp_synced = false;
        uint64_t last_timestamp_us = 0;
        uint16_t last_sequence = 0;
        uint32_t bad_streak = 0;
        uint32_t good_streak = 0;
      };
      std::array<TimestampCheck, 2> timestamp_checks{};
      const prism::LidarModel requested_lidar_model =
          static_cast<prism::LidarModel>(requested_lidar_model_.load(
              std::memory_order_acquire));
      std::vector<prism::LidarPoint> pending_lidar_preview;
      pending_lidar_preview.reserve(8192u);
      uint64_t received_lidar_points = 0;
      auto last_lidar_preview_post = std::chrono::steady_clock::now();
      auto imu_handler = [this, &last_imu_post, &last_imu_plot_post,
                   &imu_rate_samples, &imu_device_rates, &last_imu_rate_trace, &received_imu_samples,
                   &received_fsync_events, &last_fsync_sample_us,
                   &last_fsync_delay_valid,
                   &timestamp_checks](
                      const prism::ImuSample& sample) {
            const int sensor = static_cast<int>(sample.sensor_id);
            if (sensor < 0 || sensor >= static_cast<int>(received_imu_samples.size())) {
              return;
            }
            dataset_recorder_.appendImu(sample);
            if(auto raw=rawRecording())raw->appendImu(sample);
            const uint64_t received_count = ++received_imu_samples[sensor];
            if (sample.fsync_event) {
              ++received_fsync_events[sensor];
              last_fsync_sample_us[sensor] = sample.timestamp_us;
              last_fsync_delay_valid[sensor] = sample.fsync_delay_valid;
            }
            const auto now = std::chrono::steady_clock::now();
            auto& rate_tracker = imu_rate_samples[sensor];
            rate_tracker.add(now);
            if (now - last_imu_plot_post[sensor] >=
                kImuPlotSamplePeriod) {
              last_imu_plot_post[sensor] = now;
              queueImuPlotSample(sample, now);
            }

            auto& timestamp_check = timestamp_checks[sensor];
            const uint16_t current_sequence =
                static_cast<uint16_t>(sample.sample_id & 0xffffu);
            const bool timestamp_valid = sample.timestamp_us != 0;
            const bool timestamp_domain_changed =
                timestamp_check.initialized &&
                sample.timestamp_synced != timestamp_check.last_timestamp_synced;
            const uint16_t sequence_delta = timestamp_check.initialized
                                                ? static_cast<uint16_t>(
                                                      current_sequence -
                                                      timestamp_check.last_sequence)
                                                : 0u;
            const bool expected_fsync_reanchor =
                prism_viewer::shouldRebaselineForSyncedFsync(
                    timestamp_check.initialized, sample.timestamp_synced,
                    sample.fsync_event, sample.fsync_delay_valid,
                    sample.sample_gap, sequence_delta) ||
                prism_viewer::shouldRebaselineForFirstUtcFsync(
                    timestamp_check.initialized, sample.timestamp_synced,
                    sample.fsync_event, sample.fsync_delay_valid,
                    sample.sample_gap, sequence_delta,
                    timestamp_check.last_timestamp_us, sample.timestamp_us);

            auto& device_rate=imu_device_rates[sensor];
            device_rate.add(sample.timestamp_us,current_sequence,
                sample.timestamp_synced,expected_fsync_reanchor,sample.sample_gap);
            if (qEnvironmentVariableIsSet("PRISM_PROFILE_TRACE") &&
                now-last_imu_rate_trace[sensor]>=std::chrono::seconds(1)) {
              last_imu_rate_trace[sensor]=now;
              std::cerr << "IMU_RATE sensor=" << sensor << " samples=" << received_count
                  << " sample_hz=" << device_rate.rate() << " rx_hz=" << rate_tracker.rate(now)
                  << " intervals=" << device_rate.intervals() << " sum_us=" << device_rate.sumUs()
                  << " min_us=" << device_rate.minUs() << " max_us=" << device_rate.maxUs()
                  << " sequence_faults=" << device_rate.sequenceFaults()
                  << " clock_faults=" << device_rate.clockFaults() << '\n';
            }

            // Local sensor-board time and synchronized UTC are different time
            // domains.  Every valid synchronized FSYNC sample can replace the
            // extrapolated sample clock with the precise PPS anchor.  When the
            // sequence is continuous and PL reports no sample gap, that clock
            // correction is not a sampling-interval failure.  Establish a
            // fresh baseline and check again from the following sample.
            if (!timestamp_valid || timestamp_domain_changed ||
                expected_fsync_reanchor) {
              timestamp_check.bad_streak = 0;
              // An expected periodic re-anchor must not conceal an alarm
              // raised by an actual earlier stream fault, nor interrupt its
              // run of good samples toward recovery.
              if (!expected_fsync_reanchor) {
                timestamp_check.good_streak = 0;
                if (timestamp_check.alarm) {
                  timestamp_check.alarm = false;
                  updateImuTimestampAlarm(sensor, false, QString());
                }
              }
            } else if (timestamp_check.initialized) {
              const bool timestamp_regressed =
                  sample.timestamp_us <= timestamp_check.last_timestamp_us;
              const bool sequence_repeated = sequence_delta == 0;
              const uint64_t total_delta_us = timestamp_regressed
                                            ? 0
                                            : sample.timestamp_us -
                                                  timestamp_check.last_timestamp_us;
              const uint64_t interval_us = sequence_repeated
                                               ? 0
                                               : (total_delta_us + sequence_delta / 2u) /
                                                     sequence_delta;
              const bool interval_bad = timestamp_regressed || sequence_repeated ||
                                        interval_us < 250 || interval_us > 4000;
              if (interval_bad) {
                timestamp_check.good_streak = 0;
                ++timestamp_check.bad_streak;
                const bool severe = timestamp_regressed || sequence_repeated ||
                                    interval_us > 10000;
                if (!timestamp_check.alarm &&
                    (severe || timestamp_check.bad_streak >= 3)) {
                  timestamp_check.alarm = true;
                  const QString detail = timestamp_regressed
                                             ? QStringLiteral("regression/repeat: previous=%1 us current=%2 us")
                                                   .arg(timestamp_check.last_timestamp_us)
                                                   .arg(sample.timestamp_us)
                                         : sequence_repeated
                                             ? QStringLiteral("duplicate sample detected")
                                             : QStringLiteral("delta=%1 us over %2 samples (%3 us/sample)")
                                                   .arg(total_delta_us)
                                                   .arg(sequence_delta)
                                                   .arg(interval_us);
                  const QString context = QStringLiteral(
                      " | fsync=%1 synced=%2 flags=0x%3 gap=%4")
                                              .arg(sample.fsync_event ? 1 : 0)
                                              .arg(sample.timestamp_synced ? 1 : 0)
                                              .arg(sample.flags, 4, 16,
                                                   QLatin1Char('0'))
                                              .arg(sample.sample_gap ? 1 : 0);
                  updateImuTimestampAlarm(sensor, true, detail + context);
                }
              } else {
                timestamp_check.bad_streak = 0;
                if (timestamp_check.alarm) {
                  ++timestamp_check.good_streak;
                  if (timestamp_check.good_streak >= 1000) {
                    timestamp_check.alarm = false;
                    timestamp_check.good_streak = 0;
                    updateImuTimestampAlarm(sensor, false, QString());
                  }
                }
              }
            } else if (timestamp_valid) {
              timestamp_check.initialized = true;
            }
            if (timestamp_valid) {
              timestamp_check.initialized = true;
              timestamp_check.last_timestamp_us = sample.timestamp_us;
              timestamp_check.last_sequence = current_sequence;
              timestamp_check.last_timestamp_synced = sample.timestamp_synced;
            } else {
              timestamp_check.initialized = false;
            }

            if (now - last_imu_post[sensor] >= kImuUiPeriod) {
              last_imu_post[sensor] = now;
              const double sample_rate = device_rate.rate();
              queueImuUiUpdate(sample, received_count, sample_rate,
                               received_fsync_events[sensor],
                               last_fsync_sample_us[sensor],
                               last_fsync_delay_valid[sensor],rate_tracker.rate(now),
                               device_rate.sequenceFaults(),device_rate.clockFaults(),
                               device_rate.minUs(),device_rate.maxUs(),device_rate.anchored());
            }
          };
      prism_runtime::ImuSampleObserver imu_samples(imu_handler);
      prism_runtime::LidarStream lidar_stream(
          client_, [this, requested_lidar_model, &pending_lidar_preview,
                   &received_lidar_points, &last_lidar_preview_post](
                       const prism::LidarPointBatch& batch) {
            if (batch.model != requested_lidar_model) {
              throw std::runtime_error(
                  "received LiDAR points for a model other than the explicit selection");
            }
            dataset_recorder_.appendLidar(batch);
            received_lidar_points += batch.points.size();
            const auto now = std::chrono::steady_clock::now();
            if (!lidar_ui_enabled_.load(std::memory_order_acquire)) {
              pending_lidar_preview.clear();
              last_lidar_preview_post = now;
              return;
            }
            pending_lidar_preview.insert(pending_lidar_preview.end(),
                                         batch.points.begin(),
                                         batch.points.end());
            if (now - last_lidar_preview_post <
                std::chrono::milliseconds(50)) {
              return;
            }
            last_lidar_preview_post = now;
            queueLidarPreview(std::move(pending_lidar_preview), batch.model,
                              received_lidar_points, batch.batch_id,
                              batch.timestamp_synced);
            pending_lidar_preview.clear();
            pending_lidar_preview.reserve(8192u);
          },
          [this, requested_lidar_model](
              const prism::LidarImuSample& sample) {
            if (sample.model != requested_lidar_model) {
              throw std::runtime_error(
                  "received LiDAR IMU for a model other than the explicit selection");
            }
            dataset_recorder_.appendLidarImu(sample);
          });
      prism_runtime::RoverRtcmStream rover_rtcm_stream(
          client_, [this](const prism::RoverRtcmChunkView& chunk) {
            dataset_recorder_.appendRoverRtcm(chunk);
          });
      // VIDEO_START enables both camera and IMU forwarding on all supported
      // Agent profiles, including 1.2.x. Do not create a second IMU owner.
      appendLog(QStringLiteral("Camera and IMU started in one acquisition session"));
      if(profile_preview)appendLog(QStringLiteral("Profile camera preview; original RAW8 recording available over USB3; timing semantics come from each validated image"));
      if (requested_lidar_model != prism::LidarModel::None) {
        try {
          withClientIo([&lidar_stream, requested_lidar_model]() {
            lidar_stream.start(requested_lidar_model);
          });
          updateLidarStatus(withClientIo(
              [this]() { return client_.lidarStatus(); }));
          appendLog(QStringLiteral("LiDAR started model=%1")
                        .arg(QString::fromLatin1(prism::lidarModelName(requested_lidar_model))));
        } catch (...) {
          try {
            aggregate_stream_stop_attempted = true;
            withClientIo([this]() { client_.stopVideo(); });
            video_started = false;
          } catch (const std::exception& stop_error) {
            appendLog(QStringLiteral(
                          "Capture rollback failed after LiDAR start error: %1")
                          .arg(stop_error.what()));
          }
          throw;
        }
      }
      if(!profile_preview) {
        withClientIo([&rover_rtcm_stream]() { rover_rtcm_stream.start(); });
        appendLog(QStringLiteral("Rover RTCM stream started; only CRC-valid RTCM3 is recorded"));
      }
      updateStatus(uiText("Running", "运行中"));

      const auto capture_started_at = std::chrono::steady_clock::now();
      last_completed_camera_frame_set_at = capture_started_at;
      last_usb_frame_at = capture_started_at;
      last_video_chunk_at = capture_started_at;
      auto next_device_info_query =
          capture_started_at + std::chrono::milliseconds(500);
      uint64_t accounted_cors_command_time_us =
          cors_usb_command_time_us_.load(std::memory_order_acquire);
      const auto compensateCorsUsbCommandTime = [&]() {
        const uint64_t current =
            cors_usb_command_time_us_.load(std::memory_order_acquire);
        const uint64_t delta = current - accounted_cors_command_time_us;
        if (delta != 0u) {
          last_completed_camera_frame_set_at +=
              std::chrono::microseconds(delta);
          accounted_cors_command_time_us = current;
        }
      };
      appendLog(profile_preview ? QStringLiteral("Independent camera progress watchdog armed; healthy lanes continue if another lane is missing") : QStringLiteral(
                    "Camera progress monitor armed: timeout=%1 ms; "
                    "complete images from any connected camera count as progress")
                    .arg(std::chrono::duration_cast<std::chrono::milliseconds>(
                             kCameraFrameSetProgressTimeout)
                             .count()));
      auto throwIfCameraFrameSetProgressStalled =
          [&](std::chrono::steady_clock::time_point now) {
            if (!status.enabled) return; // Explicit IMU/auxiliary-only session.
            compensateCorsUsbCommandTime();
            now = std::chrono::steady_clock::now();
            const auto camera_progress_age =
                now - last_completed_camera_frame_set_at;
            if (camera_progress_age < kCameraFrameSetProgressTimeout) return;

            camera_progress_stalled = true;
            const auto stalled_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    camera_progress_age)
                    .count();
            const auto usb_idle_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - last_usb_frame_at)
                    .count();
            std::ostringstream error;
            error << "Camera progress stalled: no complete camera image for "
                  << stalled_ms << " ms";
            if (last_completed_camera_frame_id.has_value()) {
              error << ", last complete frame-id="
                    << *last_completed_camera_frame_id;
            } else {
              error << ", no complete camera image received since stream start";
            }
            error << ", last delivered USB frame=" << usb_idle_ms << " ms ago";
            if (last_video_chunk_frame_id.has_value()) {
              const auto video_idle_ms =
                  std::chrono::duration_cast<std::chrono::milliseconds>(
                      now - last_video_chunk_at)
                      .count();
              error << ", video chunks received=" << received_video_chunks
                    << ", last video chunk frame-id="
                    << *last_video_chunk_frame_id << " (" << video_idle_ms
                    << " ms ago)"
                    << ", discarded incomplete frame sets="
                    << discarded_incomplete_camera_frame_sets;
            } else {
              error << ", no video chunks delivered to the capture loop";
            }
            auto diagnostic = camera_assembler.pendingDiagnostic();
            if (diagnostic) {
              error << ". Pending " << diagnostic->describe();
            } else if (camera_assembler.lastDiscardedDiagnostic()) {
              diagnostic = camera_assembler.lastDiscardedDiagnostic();
              error << ". Last discarded (not a new frame): " << diagnostic->describe();
            } else {
              error << ". Shared camera pipeline/link stalled; individual camera cannot be determined";
            }
            queueCameraTransferDiagnostic(diagnostic, true);
            if (capture_device_info.has_value()) {
              error << ", last-observed camera-streaming-mask=0x" << std::hex
                    << static_cast<unsigned int>(
                           capture_device_info->camera_streaming_mask)
                    << ", sensor-board-error-flags=0x"
                    << capture_device_info->sensor_board_error_flags << std::dec;
              if (!capture_device_info->sensor_board_error.empty()) {
                error << ", reported device error: " << capture_device_info->sensor_board_error;
              }
              if (capture_device_info_at.has_value()) {
                const auto device_info_age_ms =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        now - *capture_device_info_at)
                        .count();
                error << " (" << device_info_age_ms << " ms old)";
              }
            }
            error << ". Waiting for camera recovery; other streams continue.";
            appendLog(QString::fromStdString(error.str()));
            last_completed_camera_frame_set_at = now;
          };
      unsigned consecutive_usb_read_errors = 0;
      std::exception_ptr capture_error;
      try {
        if(capture_product==prism_viewer::CaptureProduct::Strict415RSV0) {
          try {
            camera_exposure_operation_running_=true;
            post([this](){native_camera_control_panel_->setBusy(true);refreshControls();});
            withClientIo([this](){native_camera_control_.begin(client_,prism_viewer::NativeControlRequest{});});
          } catch(const std::exception& ex) {publishCameraExposureError(toQString(ex.what()));}
        }
        while (!stop_requested_) {
          auto expired = camera_assembler.expire();
          for (auto id : expired.discarded_incomplete_frame_ids)
            withClientIo([this, id]() { client_.sendVideoAck(id); });
          for (auto& partial : expired.partial_frames)
            handleCompletedCameraFrame(std::move(partial), false);
          if (!expired.discarded_diagnostics.empty())
            queueCameraTransferDiagnostic(expired.discarded_diagnostics.back(), false);
          compensateCorsUsbCommandTime();
          /*
           * SDK commands synchronously consume the shared USB IN endpoint and
           * defer stream frames until the command response arrives. Exclude
           * that interval from the camera-progress budget: the capture worker
           * cannot assemble or acknowledge a frame set while it is inside
           * command().
           */
          const auto exposure_operation_started_at =
              std::chrono::steady_clock::now();
          throwIfCameraFrameSetProgressStalled(exposure_operation_started_at);
          const auto camera_progress_age_before_exposure =
              exposure_operation_started_at -
              last_completed_camera_frame_set_at;
          const bool exposure_operation_processed =
              processPendingCameraExposureOperation(true);
          auto loop_now = std::chrono::steady_clock::now();
          if (exposure_operation_processed) {
            /*
             * A live exposure transaction can fill the SDK deferred-frame
             * queue. If progress was fresh when the command began, give the
             * worker a full watchdog interval to drain it. A request made after
             * progress was already stale may compensate only for its own
             * synchronous command time; repeated requests must not conceal an
             * existing camera stall.
             */
            if (camera_progress_age_before_exposure <
                kCameraControlCommandFreshnessLimit) {
              last_completed_camera_frame_set_at = loop_now;
            } else {
              last_completed_camera_frame_set_at +=
                  loop_now - exposure_operation_started_at;
            }
            /*
             * Do not chain periodic commands immediately after exposure. Drain
             * the SDK's deferred stream frames first so the four-frame video
             * credit window can be acknowledged promptly.
             */
            next_device_info_query = loop_now + std::chrono::seconds(1);
            appendLog(QStringLiteral(
                "Runtime exposure operation processed; prioritizing deferred "
                "camera and IMU frames"));
          }

          throwIfCameraFrameSetProgressStalled(loop_now);
          // GNSS/RTK and device diagnostics are independent of camera presence.
          // Their existing rate limits still bound control traffic.
          if((!profile_preview||dataset_recorder_.isActive())&&!exposure_operation_processed&&!client_.cameraControlPending())
            withClientIo([this](){queryGnssObservations();});
          if (native_camera_control_.expired())
            publishCameraExposureError(uiText(
                "Exposure response not confirmed; capture continues, no automatic retry",
                "曝光响应尚未确认；采集继续，不自动重试"));
          if (loop_now >= next_device_info_query &&
              (capture_product!=prism_viewer::CaptureProduct::Strict415RSV0 || !client_.cameraControlPending())) {
            const auto query_started_at = std::chrono::steady_clock::now();
            try {
              const auto status =
                  withClientIo([this]() { return readDeviceInfo(client_); });
              const auto& info = status.info;
              capture_device_info = info;
              capture_device_info_at = std::chrono::steady_clock::now();
              updateDeviceInfo(info, status.time_sync_provider);
              if(!profile_preview||dataset_recorder_.isActive()) {
                updateGnssTimingStatus(withClientIo(
                    [this]() { return client_.gnssTimingStatus(); }));
                withClientIo([this]() { queryGnssReceptionStatus(); });
              }
              if (!info.sensor_board_online) {
                appendLog(QStringLiteral(
                    "DeviceInfo reports sensor-board offline; waiting while other streams continue"));
                updateStatus(
                    uiText("Sensor-board offline; other streams continue",
                           "Sensor Board 离线，等待恢复；其他数据继续采集"));
              }
              if (requested_lidar_model != prism::LidarModel::None) {
                try {
                  updateLidarStatus(withClientIo(
                      [this]() { return client_.lidarStatus(); }));
                } catch (const std::exception& lidar_error) {
                  appendLog(QStringLiteral("LiDAR status refresh failed: %1")
                                .arg(lidar_error.what()));
                }
              }
            } catch (const std::exception& ex) {
              appendLog(QStringLiteral("DeviceInfo refresh failed: %1")
                            .arg(ex.what()));
            }
            const auto query_finished_at = std::chrono::steady_clock::now();
            last_completed_camera_frame_set_at +=
                query_finished_at - query_started_at;
            next_device_info_query =
                query_finished_at + std::chrono::seconds(1);
            loop_now = query_finished_at;
          }

          prism::Frame frame;
          try {
            frame = withClientIo([this]() {
              return client_.readFrame(
                  cors_session_.active() ? 100u : 1000u);
            });
          } catch (const std::exception& ex) {
            if (prism::capture::isReadTimeout(ex)) continue;
            ++consecutive_usb_read_errors;
            if (consecutive_usb_read_errors == 1) {
              appendLog(
                  QStringLiteral("Device frame read failed: %1").arg(ex.what()));
            }
            if (!client_.keepaliveEnabled() ||
                consecutive_usb_read_errors >= 3) {
              throw std::runtime_error(
                  "Device transport stopped responding after " +
                  std::to_string(consecutive_usb_read_errors) +
                  " consecutive read failures: " + ex.what());
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
          }
          consecutive_usb_read_errors = 0;
          last_usb_frame_at = std::chrono::steady_clock::now();

          // Matching control replies alone are consumed. Camera/IMU frames,
          // including exposure-transition frames, keep their original path.
          try {
            prism::CameraControlStatus accepted;
            if (native_camera_control_.accept(client_, frame, accepted)) {
              publishNativeLive(accepted);
              continue;
            }
          } catch (const std::exception& ex) {
            publishCameraExposureError(toQString(ex.what()));
            continue;
          }

          if(profile_preview){
            auto fault=prism::capture::parseProfileGpuFault(frame);
            if(fault){
              if(auto raw=rawRecording())raw->finish("GPU compression fault during RAW8 recording");
              const auto camera=fault->camera;
              const QString message=fault->unavailable?
                  uiText("GPU unavailable — RAW preview stopped; no CPU fallback","GPU 不可用：RAW 预览已停止，不回退 CPU"):
                  uiText("GPU compression failed — RAW preview stopped; no CPU fallback","GPU 压缩失败：RAW 预览已停止，不回退 CPU");
              appendLog(QStringLiteral("Camera%1: %2").arg(camera).arg(message));
              post([this,camera,message](){
                applyProfileGpuFault(camera,message);
              });
              continue;
            }
          }

          if (imu_samples.handleFrame(frame)) {
            continue;
          }
          if (lidar_stream.handleFrame(frame)) {
            continue;
          }
          if (rover_rtcm_stream.handleFrame(frame)) {
            continue;
          }

          if (frame.type == prism::FrameType::Heartbeat) {
            const auto heartbeat = prism_runtime::parseHeartbeat(frame);
            updateHeartbeat(heartbeat);
          } else if (frame.type == prism::FrameType::VideoChunk) {
            const auto chunk = prism_runtime::parseVideoChunkView(frame);
            if(chunk.flags & prism::capture::kIndependentImage) {
              last_video_chunk_at=last_usb_frame_at=std::chrono::steady_clock::now();
              last_video_chunk_frame_id=chunk.frame_id;
              ++received_video_chunks;
              try {
                auto image=profile_assembler.ingest(chunk);
                if(!image)continue;
                profile_credits.acknowledge(image->frame_id,[&](uint32_t id){withClientIo([&](){client_.sendVideoAck(id);});});
                last_completed_camera_frame_set_at=std::chrono::steady_clock::now();
                last_completed_camera_frame_id=image->frame_id;
                const auto camera=image->camera;
                const auto count=++profile_counts[camera];
                if(count==1)profile_first[camera]=last_completed_camera_frame_set_at;
                double elapsed=std::chrono::duration<double>(last_completed_camera_frame_set_at-profile_first[camera]).count();
                double fps=elapsed>0?double(count-1)/elapsed:0;
                const bool is_raw8=prism_viewer::common::isRaw8Format(image->format);
                if(count>=4&&is_raw8)profile_measured_millifps_[camera].store(unsigned(fps*1000));
                if(auto raw=rawRecording())raw->append(*image);
                const QString detail=QStringLiteral("%1 · %2×%3 · frame %4 · %5 FPS · %6 MiB")
                    .arg(is_raw8?QStringLiteral("002 RAW8 GPU lossless / mono preview"):
                         QStringLiteral("001 ISP JPEG"))
                    .arg(image->width).arg(image->height).arg(count).arg(fps,0,'f',2)
                    .arg(double(image->encoded.size())/1048576.0,0,'f',2);
                CameraPreviewJob job;job.frame_id=image->frame_id;job.independent_image=true;
                if(capture_product==prism_viewer::CaptureProduct::Mixed21312V0) job.raw_group_mask=0x06;
                job.stats[camera]=detail;
                job.received_frame_sets=++received_camera_frame_sets;
                camera_lane_progress_.receive(static_cast<uint8_t>(1u << camera),
                    job.received_frame_sets, cameraMonotonicMs());
                job.generation=camera_preview_generation_.load(std::memory_order_acquire);
                traceProfilePreview("rx",job.generation,camera,job.frame_id,job.received_frame_sets,0,
                    is_raw8&&image->encoded.size()>=prism::capture::kRaw8HeaderBytes?
                    prism::capture::rawLe32(image->encoded.data()+24):0);
                job.formats[camera]=image->format;job.jpeg[camera]=std::move(image->encoded);
                job.group_key=prism_viewer::ui::rawPreviewGroupHint(job.jpeg[camera],camera,image->format);
                job.maximum_preview_size=QSize(camera_preview_width_.load(),camera_preview_height_.load());
                enqueueCameraPreview(std::move(job));
              } catch(const std::exception& e) {
                if(auto raw=rawRecording())raw->finish(std::string("RAW8 USB assembly failure: ")+e.what());
                appendLog(QStringLiteral("Independent camera frame rejected: %1").arg(QString::fromUtf8(e.what())));
                withClientIo([&](){client_.sendVideoAck(chunk.frame_id);});
              }
              continue;
            }
            last_video_chunk_at = std::chrono::steady_clock::now();
            last_video_chunk_frame_id = chunk.frame_id;
            ++received_video_chunks;
            auto result = camera_assembler.ingest(chunk);
            for (const auto& diagnostic : result.discarded_diagnostics) {
              appendLog(QString::fromStdString(diagnostic.describe()));
            }
            if (!result.discarded_diagnostics.empty()) {
              queueCameraTransferDiagnostic(result.discarded_diagnostics.back(), false);
            }
            for (uint32_t discarded : result.discarded_incomplete_frame_ids) {
              ++discarded_incomplete_camera_frame_sets;
              appendLog(
                  QStringLiteral(
                      "Discarding and acknowledging incomplete or corrupt "
                      "four-camera frame set %1")
                      .arg(discarded));
              /*
               * A transmitted frame set consumes one server flow-control
               * credit even when one camera image is corrupt or incomplete.
               * The assembler emits every retired ID exactly once.
               */
              withClientIo([this, discarded]() {
                client_.sendVideoAck(discarded);
              });
            }
            for (auto& partial : result.partial_frames)
              handleCompletedCameraFrame(std::move(partial), false);
            if (!result.discarded_diagnostics.empty())
              queueCameraTransferDiagnostic(result.discarded_diagnostics.back(), false);
            if (!result.completed.has_value()) continue;
            handleCompletedCameraFrame(std::move(*result.completed));
          } else if (frame.type == prism::FrameType::VideoMeta) {
            const auto meta = prism_runtime::parseVideoMeta(frame);
            std::optional<prism_viewer::transfer::CameraFrameSet> completed =
                camera_assembler.addMetadata(meta);
            if (completed.has_value()) {
              handleCompletedCameraFrame(std::move(*completed));
            }
            const auto metadata_now = std::chrono::steady_clock::now();
            if (!profile_preview && camera_preview_enabled_.load(std::memory_order_acquire) &&
                metadata_now >= next_metadata_ui_update) {
              updateMeta(meta);
              next_metadata_ui_update = metadata_now + kMetadataUiPeriod;
            }
          }
        }
      } catch (...) {
        capture_error = std::current_exception();
      }

      std::exception_ptr rover_rtcm_stop_error;
      try {
        withClientIo([&rover_rtcm_stream]() { rover_rtcm_stream.stop(); });
      } catch (...) {
        rover_rtcm_stop_error = std::current_exception();
      }
      std::exception_ptr lidar_stop_error;
      try {
        withClientIo([&lidar_stream]() { lidar_stream.stop(); });
      } catch (...) {
        lidar_stop_error = std::current_exception();
      }
      std::exception_ptr stop_error;
      aggregate_stream_stop_attempted = true;
      try {
        if(capture_product==prism_viewer::CaptureProduct::Strict415RSV0)profile_credits.stopping();
        withClientIo([this]() { client_.stopVideo(); });
        // VIDEO_STOP is the aggregate Camera + IMU stop transaction.
        video_started = false;
      } catch (...) {
        stop_error = std::current_exception();
      }
      if (capture_error) {
        if (rover_rtcm_stop_error) {
          try {
            std::rethrow_exception(rover_rtcm_stop_error);
          } catch (const std::exception& ex) {
            appendLog(QStringLiteral(
                          "Capture error cleanup could not confirm rover RTCM stop: %1")
                          .arg(ex.what()));
          }
        }
        if (lidar_stop_error) {
          try {
            std::rethrow_exception(lidar_stop_error);
          } catch (const std::exception& ex) {
            appendLog(QStringLiteral(
                          "Capture error cleanup could not confirm LiDAR stop: %1")
                          .arg(ex.what()));
          }
        }
        if (stop_error) {
          try {
            std::rethrow_exception(stop_error);
          } catch (const std::exception& ex) {
            appendLog(
                QStringLiteral("Capture error cleanup could not confirm "
                               "aggregate stream stop: %1")
                    .arg(ex.what()));
          }
        }
        std::rethrow_exception(capture_error);
      }
      if (rover_rtcm_stop_error) {
        std::rethrow_exception(rover_rtcm_stop_error);
      }
      if (lidar_stop_error) std::rethrow_exception(lidar_stop_error);
      if (stop_error) std::rethrow_exception(stop_error);
      appendLog(QStringLiteral("Streams stopped"));
      updateStatus(uiText("Stopped", "已停止"));
    } catch (const std::exception& ex) {
      appendLog(QStringLiteral("Error: %1").arg(ex.what()));
      if(auto raw=rawRecording())raw->finish(std::string("Capture failed: ")+ex.what());
      updateStatus(uiText("Error: %1", "错误：%1").arg(ex.what()));
      /*
       * Attempt the aggregate stop at most once. This still covers a remote
       * stream that started before its start acknowledgement was lost. Any
       * capture transaction error then closes the transport because private
       * SDK deferred frames cannot be safely reused by a fresh assembler.
       */
      if (aggregate_stream_start_attempted &&
          !aggregate_stream_stop_attempted && client_.isOpen()) {
        aggregate_stream_stop_attempted = true;
        try {
          withClientIo([this]() { client_.stopVideo(); });
          appendLog(QStringLiteral(
              "Capture error rollback stopped camera and IMU streams"));
        } catch (const std::exception& stop_error) {
          appendLog(QStringLiteral(
                        "Capture error rollback could not confirm stream stop: %1")
                        .arg(stop_error.what()));
        }
      }
      if (aggregate_stream_start_attempted && client_.isOpen()) {
        cors_session_.requestStop();
        withClientIo([this]() { client_.closeDevice(); });
        appendLog(camera_progress_stalled
                      ? QStringLiteral(
                            "USB session closed after camera frame-set stall "
                            "to discard queued stream frames; reopen the device "
                            "before retrying")
                      : QStringLiteral(
                            "USB session closed after capture transaction "
                            "error to discard queued stream frames; reopen the "
                            "device before retrying"));
        post([this]() {
          latest_device_info_valid_ = false;
          latest_gnss_timing_status_.reset();
          latest_device_versions_valid_ = false;
          latest_rk_heartbeat_time_us_ = 0;
          device_info_panel_->setDeviceOpen(false);
          camera_encoding_panel_->setDeviceOpen(false);
          camera_exposure_panel_->setDeviceOpen(false);
          wifi_hotspot_panel_->setDeviceOpen(false);
          cors_panel_->setDeviceOpen(false);
          time_sync_label_->setText(
              uiText("Time sync: device closed", "时间同步：设备已关闭"));
          host_time_sync_label_->setText(uiText(
              "Host/device clock: device closed", "主机/设备时钟：设备已关闭"));
        });
      }
      appendLog(client_.isOpen()
                    ? QStringLiteral(
                          "USB device remains open after capture error")
                    : QStringLiteral(
                          "USB transport is no longer available after capture error"));
    }

    cancelPendingCameraExposureOperation(
        uiText("Capture stopped before the exposure request was processed",
               "采集已停止，曝光请求尚未执行"));
    worker_running_ = false;
    post([this]() {
      if(auto raw=rawRecording())raw->finish();
      if (dataset_recorder_.isActive()) stopImuRecording();
      refreshControls();
    });
  }

  QComboBox* device_selector_ = nullptr;
  QPushButton* refresh_devices_button_ = nullptr;
  QPushButton* open_device_button_ = nullptr;
  QPushButton* open_network_button_ = nullptr;
  QPushButton* close_device_button_ = nullptr;
  QPushButton* start_button_ = nullptr;
  QPushButton* stop_button_ = nullptr;
  QPushButton* host_time_sync_button_ = nullptr;
  QPushButton* system_upgrade_button_ = nullptr;
  QPushButton* log_button_ = nullptr;
  QComboBox* language_selector_ = nullptr;
  QLabel* status_label_ = nullptr;
  QLabel* time_sync_label_ = nullptr;
  QLabel* host_time_sync_label_ = nullptr;
  QTabWidget* tabs_ = nullptr;
  DeviceInfoPanel* device_info_panel_ = nullptr;
  QWidget* camera_page_ = nullptr;
  CameraEncodingPanel* camera_encoding_panel_ = nullptr;
  CameraExposurePanel* camera_exposure_panel_ = nullptr;
  prism_viewer::ui::MixedExposurePanel* mixed_exposure_panel_ = nullptr;
  prism_viewer::ui::NativeCameraControlPanel* native_camera_control_panel_ = nullptr;
  QWidget* imu_page_ = nullptr;
  QWidget* lidar_page_ = nullptr;
  QCheckBox* lidar_enabled_checkbox_ = nullptr;
  QComboBox* lidar_model_selector_ = nullptr;
  QSpinBox* lidar_point_size_spin_ = nullptr;
  QLabel* lidar_status_label_ = nullptr;
  QLabel* lidar_imu_playback_label_ = nullptr;
  // Use the device readback for probe/power, never an unsaved checkbox edit.
  bool lidar_communication_enabled_ = true;
  QCheckBox* lidar_network_enabled_checkbox_ = nullptr;
  QLineEdit* lidar_network_host_ip_ = nullptr;
  QLineEdit* lidar_network_netmask_ = nullptr;
  QLineEdit* lidar_network_target_ip_ = nullptr;
  QPushButton* lidar_network_refresh_button_ = nullptr;
  QPushButton* lidar_network_apply_button_ = nullptr;
  QPushButton* lidar_network_probe_button_ = nullptr;
  QPushButton* lidar_network_discover_button_ = nullptr;
  QLabel* lidar_network_status_label_ = nullptr;
  prism_viewer::ui::LidarPowerPanel* lidar_power_panel_=nullptr;
  prism_viewer::LidarPointCloudWidget* lidar_point_cloud_widget_ = nullptr;
  WifiHotspotPanel* wifi_hotspot_panel_ = nullptr;
  CorsPanel* cors_panel_ = nullptr;
  prism_viewer::ui::GnssVisualization* gnss_visualization_ = nullptr;
  uint64_t gnss_observation_cursor_=0,gnss_observation_session_=0;
  std::chrono::steady_clock::time_point next_gnss_observation_query_{};
  QWidget* dataset_page_ = nullptr;
  QTabWidget* dataset_sensor_tabs_ = nullptr;
  std::array<ImageViewLabel*, 4> image_labels_{};
  std::array<CameraStatsLabel*, 4> frame_labels_{};
  CameraZoomDialog* live_camera_zoom_dialog_ = nullptr;
  std::array<QImage, 4> latest_camera_images_{};
  std::array<bool, 4> latest_camera_full_resolution_{};
  uint32_t latest_camera_frame_id_ = 0;
  QPushButton* dataset_open_button_ = nullptr;
  QPushButton* dataset_validate_button_ = nullptr;
  QPushButton* dataset_export_rosbag_button_ = nullptr;
  QPushButton* dataset_export_images_button_ = nullptr;
  QAction* dataset_export_common_action_ = nullptr;
  QAction* dataset_export_images_action_ = nullptr;
  QAction* dataset_export_png_action_ = nullptr;
  bool dataset_image_export_available_ = false;
  QPushButton* dataset_metadata_toggle_button_ = nullptr;
  QLabel* dataset_path_label_ = nullptr;
  QLabel* dataset_summary_label_ = nullptr;
  QLabel* dataset_frame_label_ = nullptr;
  QPushButton* dataset_previous_frame_button_ = nullptr;
  QPushButton* dataset_playback_button_ = nullptr;
  QPushButton* dataset_next_frame_button_ = nullptr;
  QLabel* dataset_playback_position_label_ = nullptr;
  QSpinBox* dataset_frame_jump_spin_ = nullptr;
  QPushButton* dataset_frame_jump_button_ = nullptr;
  QSlider* dataset_frame_slider_ = nullptr;
  QTimer* dataset_playback_timer_ = nullptr;
  QButtonGroup* dataset_imu_selector_group_ = nullptr;
  QPushButton* dataset_imu0_selector_ = nullptr;
  QPushButton* dataset_imu1_selector_ = nullptr;
  QLabel* dataset_imu_status_label_ = nullptr;
  ImuPlotWidget* dataset_imu_plot_ = nullptr;
  QLabel* dataset_lidar_status_label_ = nullptr;
  QLabel* dataset_lidar_imu_status_label_ = nullptr;
  prism_viewer::LidarPointCloudWidget*
      dataset_lidar_point_cloud_widget_ = nullptr;
  std::array<ImageViewLabel*, 4> dataset_image_labels_{};
  QPlainTextEdit* dataset_details_ = nullptr;
  CameraZoomDialog* dataset_camera_zoom_dialog_ = nullptr;
  std::array<std::vector<DatasetImageEntry>, 4> dataset_camera_entries_{};
  std::array<QImage, 4> dataset_images_{};
  DatasetPlaybackData dataset_playback_data_;
  prism_viewer::ui::GnssVisualization* dataset_gnss_view_=nullptr;
  QLabel* dataset_gnss_status_=nullptr;
  QSlider* dataset_gnss_seek_=nullptr;
  size_t dataset_gnss_applied_=0;
  bool dataset_gnss_independent_view_=false;
  size_t dataset_frame_count_ = 0;
  size_t dataset_playback_cursor_ = 0;
  int dataset_current_frame_ = 0;
  std::array<uint64_t, 2> dataset_playback_imu_counts_{};
  uint64_t dataset_playback_lidar_points_ = 0;
  uint64_t dataset_playback_lidar_imu_count_ = 0;
  uint64_t dataset_playback_anchor_timestamp_us_ = 0;
  std::chrono::steady_clock::time_point dataset_playback_anchor_wall_time_{};
  // Normal playback is always 1x; only the offline self-test accelerates time.
  double dataset_playback_rate_ = 1.0;
  bool dataset_playback_active_ = false;
  bool dataset_defer_visuals_ = false;
  std::array<bool, 2> dataset_imu_visual_dirty_{};
  bool dataset_lidar_imu_visual_dirty_ = false;
  std::optional<size_t> dataset_lidar_visual_pending_;
  std::optional<int> dataset_camera_visual_pending_;
  std::unique_ptr<prism_viewer::ui::LidarPlaybackDecoder> lidar_dataset_decoder_;
  uint64_t lidar_dataset_generation_ = 0;
  std::chrono::steady_clock::time_point lidar_dataset_last_submit_{};
  std::optional<size_t> lidar_dataset_requested_, lidar_dataset_displayed_;
  QString loaded_dataset_root_;
  bool dataset_metadata_only_ = false;
  bool dataset_raw8_ = false;
  prism_viewer::dataset::Raw8Dataset raw_dataset_;
  std::unique_ptr<prism_viewer::ui::RawDatasetDecoder> raw_dataset_decoder_;
  uint64_t raw_dataset_generation_ = 0;
  uint64_t raw_dataset_min_generation_ = 0;
  size_t dataset_displayed_frame_ = 0;
  unsigned raw_dataset_gap_mask_ = 0;
  uint64_t dataset_presented_frames_ = 0;
  uint64_t raw_dataset_ready_generation_ = 0;
  bool rosbag_export_running_ = false;
  bool directory_export_running_ = false;
  std::atomic<bool> directory_export_cancel_{false};
  QPlainTextEdit* meta_text_ = nullptr;
  QTimer* profile_meta_timer_ = nullptr;
  std::array<QString,4> profile_meta_rows_{};
  QPlainTextEdit* log_text_ = nullptr;
  QDialog* log_dialog_ = nullptr;
  QCheckBox* log_auto_scroll_ = nullptr;
  QTableWidget* imu_table_ = nullptr;
  QButtonGroup* imu_selector_group_ = nullptr;
  QPushButton* imu0_selector_ = nullptr;
  QPushButton* imu1_selector_ = nullptr;
  QComboBox* imu_acceleration_unit_selector_ = nullptr;
  QComboBox* imu_angular_velocity_unit_selector_ = nullptr;
  QComboBox* imu_temperature_unit_selector_ = nullptr;
  QPushButton* imu_record_start_button_ = nullptr;
  QPushButton* imu_record_stop_button_ = nullptr;
  QLabel* imu_alarm_label_ = nullptr;
  QLabel* imu_record_status_label_ = nullptr;
  std::atomic<prism::DeviceModel> capture_model_{prism::DeviceModel::Unknown};
  bool maintenance_only_ = false; // UI-thread owned; connection remains usable for upgrade.
  bool profilePreviewEnabled() const {
    return prism_viewer::usesProfileCapture(capture_model_.load());
  }
  QTabWidget* camera_tools_ = nullptr;
  QStackedWidget* camera_stream_pages_ = nullptr;
  QLabel* raw_stream_description_ = nullptr;
  QLabel* raw_record_status_label_ = nullptr;
  ImuPlotWidget* imu_plot_ = nullptr;
  QTimer* imu_ui_timer_ = nullptr;
  QTimer* rtk_telemetry_timer_ = nullptr;
  prism_viewer::communication::DeviceSession device_session_;
  prism_runtime::Client& client_ = device_session_.client();
  const std::vector<prism::DeviceInfo>& devices_ = device_session_.devices();
  DatasetRecorder dataset_recorder_;
  std::shared_ptr<prism_viewer::dataset::Raw8Recorder> raw_recorder_;
  bool raw_aux_finalized_=true;
  std::string raw_aux_error_;
  bool recording_drop_notified_=false;
  QLabel* recording_drop_banner_=nullptr;
  std::array<std::atomic<unsigned>,4> profile_measured_millifps_{};
  QString recorded_dataset_root_;

  prism_viewer::control::OperationController operation_controller_;
  prism_viewer::cors::CorsSession cors_session_;
  std::mutex client_io_mutex_;
  std::mutex rtk_telemetry_mutex_;
  std::optional<prism_viewer::communication::RtkCorrectionStatus>
      latest_rtk_correction_status_;
  std::atomic<uint64_t> cors_usb_command_time_us_{0};
  std::chrono::steady_clock::time_point next_idle_gnss_timing_query_{};
  std::atomic<bool> gnss_reception_query_supported_{true};
  std::array<std::thread, 4> camera_preview_workers_;
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> worker_running_{false};
  std::atomic<bool> upgrade_running_{false};
  std::atomic<bool> device_logs_running_{false};
  std::atomic<bool> time_sync_running_{false};
  std::atomic<bool> wifi_operation_running_{false};
  std::atomic<bool> camera_exposure_operation_running_{false};
  std::atomic<bool> camera_encoding_operation_running_{false};
  std::atomic<bool> lidar_network_operation_running_{false};
  bool automatic_device_open_pending_ = true;
  bool automatic_device_open_scheduled_ = false;
  std::atomic<bool> camera_preview_enabled_{false};
  std::atomic<bool> imu_ui_enabled_{false};
  std::atomic<bool> lidar_ui_enabled_{false};
  std::atomic<int> requested_lidar_model_{
      static_cast<int>(prism::LidarModel::None)};
  std::atomic<bool> live_camera_zoom_visible_{false};
  std::atomic<int> live_camera_zoom_camera_{0};
  std::atomic<uint64_t> camera_preview_generation_{0};
  std::atomic<size_t> camera_preview_ui_posts_pending_{0};
  prism_viewer::ui::IndependentPreviewMailbox<DecodedCameraPreviewJob> independent_preview_mailbox_;
  prism_viewer::ui::GroupedPreviewMailbox<DecodedCameraPreviewJob> grouped_preview_mailbox_;
  std::atomic<int> camera_preview_width_{kCameraPreviewWidth};
  std::atomic<int> camera_preview_height_{kCameraPreviewHeight};
  std::mutex camera_preview_mutex_;
  std::mutex imu_ui_mutex_;
  std::mutex camera_exposure_request_mutex_;
  std::optional<CameraExposureOperationRequest>
      pending_camera_exposure_request_;
  prism_viewer::NativeCameraControl native_camera_control_;
  std::condition_variable camera_preview_wakeup_;
  std::condition_variable b8g2_preview_wakeup_;
  std::deque<CameraPreviewJob> camera_preview_jobs_;
  std::map<uint64_t, DecodedCameraPreviewJob> camera_preview_completed_;
  std::array<ImuUiSnapshot, 2> pending_imu_ui_{};
  std::array<bool, 2> pending_imu_ui_dirty_{};
  std::array<std::deque<PendingImuPlotSample>, 2>
      pending_imu_plot_samples_{};
  uint64_t camera_preview_next_sequence_ = 1;
  bool camera_preview_stop_ = false;
  std::chrono::steady_clock::time_point start_time_ = std::chrono::steady_clock::now();
  std::array<uint64_t, 4> camera_frames_{};
  prism_viewer::ui::CameraLaneProgress camera_lane_progress_;
  std::array<bool, 4> camera_missing_notice_{}; // UI thread only.
  std::array<uint64_t, 4> profile_preview_rendered_{};
  std::array<int64_t, 4> profile_preview_first_ms_{},profile_preview_last_ms_{},profile_preview_max_gap_ms_{};
  std::array<QString,4> profile_preview_fault_{};
  std::array<uint64_t, 4> profile_preview_latest_sequence_{};
  uint64_t camera_frame_sets_ = 0;
  std::array<uint64_t, 2> imu_samples_{};
  std::array<uint64_t, 2> imu_fsync_events_{};
  std::array<bool, 2> imu_timestamp_alarm_{};
  std::array<QString, 2> imu_timestamp_alarm_detail_{};
  AccelerationUnit acceleration_unit_ =
      prism_viewer::imu_units::kDefaultAccelerationUnit;
  AngularVelocityUnit angular_velocity_unit_ =
      prism_viewer::imu_units::kDefaultAngularVelocityUnit;
  TemperatureUnit temperature_unit_ =
      prism_viewer::imu_units::kDefaultTemperatureUnit;
  prism::DeviceInfo latest_device_info_;
  std::optional<prism::GnssTimingStatus> latest_gnss_timing_status_;
  TimeSyncProvider latest_time_sync_provider_ =
      TimeSyncProvider::Unsynced;
  prism_viewer::cors::CorsSessionStatus latest_cors_status_;
  prism::DeviceVersions latest_device_versions_;
  uint64_t latest_rk_heartbeat_time_us_ = 0;
  bool latest_device_info_valid_ = false;
  prism_viewer::dataset::RecordingUsbGate recording_usb_gate_;
  bool latest_device_versions_valid_ = false;
  bool native_control_available_ = false;
  QPointer<prism_viewer::ui::ViewerUpdateDialog> viewer_update_dialog_;
};

}  // namespace

namespace prism_viewer {

int runViewerApplication(int argc, char** argv) {
#if defined(Q_OS_LINUX)
  // Prism Viewer does not implement XSMP session restore. A stale
  // SESSION_MANAGER inherited from sudo, SSH, or a detached terminal makes Qt
  // attempt an ICE connection and print an authentication error before the
  // window opens. Ignore only that optional session-manager endpoint; the
  // display and X11/Wayland authentication environment remains untouched.
  qunsetenv("SESSION_MANAGER");
#endif
  QApplication app(argc, argv);
  ui::applyLightApplicationTheme(app);
  app.setApplicationName(QStringLiteral("Prism Viewer"));
  app.setApplicationVersion(QStringLiteral(PRISM_VIEWER_VERSION));
  app.setOrganizationName(QStringLiteral("Prism"));
  app.setWindowIcon(QIcon(QStringLiteral(":/branding/prism-mark.png")));
  const QStringList command_line = QCoreApplication::arguments();
  std::string sdk_version;
  try {
    sdk_version = prism_runtime::checkedSdkVersion();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    if (command_line.size() == 1)
      QMessageBox::critical(nullptr, QStringLiteral("Prism Viewer"), QString::fromUtf8(error.what()));
    return 43;
  }
  if(command_line.contains(QStringLiteral("--tls-self-test"))){
    const bool ok=QSslSocket::supportsSsl();
    std::cout<<"Viewer HTTPS runtime="<<(ok?"PASS":"FAIL")<<" "<<QSslSocket::sslLibraryVersionString().toStdString()<<'\n';return ok?0:42;
  }
  if (command_line.contains(QStringLiteral("--version"))) {
    std::cout << "Prism Viewer " << PRISM_VIEWER_VERSION
              << " | Prism SDK " << sdk_version << '\n';
    return 0;
  }
  const int device_open_self_test =
      command_line.indexOf(QStringLiteral("--device-open-self-test"));
  if (device_open_self_test >= 0) {
    communication::DeviceSession session;
    try {
      const auto& devices = session.refresh();
      if (devices.empty()) {
        std::cerr << "device open self-test: no Prism USB device found\n";
        return 20;
      }
      const communication::OpenedDevice opened = session.open(0);
      if (!session.isOpen()) {
        std::cerr << "device open self-test: SDK did not retain the USB handle\n";
        return 21;
      }
      std::cout << "device open self-test: PASS"
                << " devices=" << devices.size()
                << " camera_fps=" << opened.configuration.camera_fps
                << " serial_length=" << opened.serial_number.size()
                << " path_length=" << opened.path.size() << "\n";
      session.close();
      return 0;
    } catch (const std::exception& exception) {
      session.close();
      std::cerr << "device open self-test: FAIL: " << exception.what()
                << "\n";
      return 22;
    } catch (...) {
      session.close();
      std::cerr << "device open self-test: FAIL: unknown exception\n";
      return 23;
    }
  }
  int dataset_self_test =
      command_line.indexOf(QStringLiteral("--dataset-recorder-self-test"));
  const int imu_only_self_test = command_line.indexOf(
      QStringLiteral("--imu-only-recorder-self-test"));
  const bool test_imu_only = dataset_self_test < 0 && imu_only_self_test >= 0;
  if (test_imu_only) dataset_self_test = imu_only_self_test;
  if (dataset_self_test >= 0 &&
      dataset_self_test + 1 < command_line.size()) {
    const auto test_root =
        toFilesystemPath(command_line[dataset_self_test + 1]);
    if (test_imu_only) {
      std::error_code filesystem_error;
      std::filesystem::create_directories(test_root, filesystem_error);
      if (filesystem_error) {
        std::cerr << "cannot create IMU-only self-test directory\n";
        return 9;
      }
      const std::array<std::filesystem::path, 8> stale_full_outputs = {
          test_root / "cam0.tum", test_root / "cam1.tum",
          test_root / "cam2.tum", test_root / "cam3.tum",
          test_root / "lidar.tum", test_root / "lidar_imu.tum",
          test_root / "camera-data-0000.bin",
          test_root / "lidar-data-0000.bin"};
      for (const auto& path : stale_full_outputs) {
        std::ofstream stale_file(path, std::ios::out | std::ios::trunc);
        stale_file << "stale full-dataset output\n";
        if (!stale_file.good()) {
          std::cerr << "cannot seed IMU-only overwrite self-test\n";
          return 9;
        }
      }
    }
    const bool mono = !test_imu_only && command_line.contains(QStringLiteral("--mono"));
    DatasetRecorder::ReceivedStreamsPolicy fixture_policy;
    if (mono) fixture_policy.device_model = prism::deviceModelName(prism::DeviceModel::Prism413GSV0Mono);
    DatasetRecorder recorder;
    std::string error;
    if (!recorder.start(
            test_root, true,
            test_imu_only ? DatasetRecordingMode::ImuOnly
                          : DatasetRecordingMode::Full,
            true, DatasetTimestampDomain::UnixUtc, &error, 3, true, &fixture_policy)) {
      std::cerr << "dataset recorder start failed: " << error << "\n";
      return 10;
    }
    prism::DeviceInfo time_sync_info;
    time_sync_info.info_version = 4u;
    time_sync_info.sensor_board_online = true;
    time_sync_info.sensor_board_time_synced = true;
    time_sync_info.imu_time_synced_mask = 0x03u;
    recorder.appendTimeSync(
        time_sync_info, communication::TimeSyncProvider::Gps,
        1780000000000000ULL);
    recorder.appendTimeSync(
        time_sync_info, communication::TimeSyncProvider::RkPtp,
        1780000001000000ULL);
    recorder.appendTimeSync(
        time_sync_info, communication::TimeSyncProvider::Gps,
        1780000002000000ULL);
    bool in_progress_manifest_ok = false;
    {
      std::ifstream in_progress_manifest(test_root / "dataset.info");
      for (std::string line;
           std::getline(in_progress_manifest, line);) {
        in_progress_manifest_ok =
            in_progress_manifest_ok || line == "complete=0";
      }
    }
    prism::ImuSample imu0;
    imu0.sensor_id = 0;
    imu0.timestamp_us = 1780000000000000ULL;
    imu0.timestamp_synced = true;
    prism::ImuSample imu1 = imu0;
    imu1.sensor_id = 1;
    imu1.timestamp_us += 100;
    prism::ImuSample unsynced_imu0 = imu0;
    unsynced_imu0.timestamp_synced = false;
    prism::ImuSample unsynced_imu1 = imu1;
    unsynced_imu1.timestamp_synced = false;
    const auto warmRecorder = [](DatasetRecorder& target, uint64_t first_recorded_us,
                                 unsigned mask) {
      for (uint32_t i = 0; i <= 200; ++i) {
        for (unsigned id = 0; id < 2; ++id) {
          if (!(mask & (1u << id))) continue;
          prism::ImuSample startup;
          startup.sensor_id = static_cast<uint8_t>(id);
          startup.timestamp_synced = true;
          startup.timestamp_us = first_recorded_us - 251250 + i * 1250 + id * 100;
          startup.sample_id = i;
          target.appendImu(startup);
        }
      }
    };
    recorder.appendImu(unsynced_imu0);
    recorder.appendImu(unsynced_imu1);
    warmRecorder(recorder, imu0.timestamp_us, 3);
    recorder.appendImu(imu0);
    recorder.appendImu(imu1);
    std::array<std::vector<uint8_t>, 4> jpeg;
    for (size_t camera = 0; camera < jpeg.size(); ++camera) {
      QImage test_image = mono ? QImage(1280, 1024, QImage::Format_Grayscale8)
                               : QImage(64, 48, QImage::Format_RGB888);
      if (mono) test_image.fill(static_cast<uint>(32 + camera * 48));
      else test_image.fill(QColor::fromHsv(static_cast<int>(camera) * 75, 220, 230));
      QByteArray encoded;
      QBuffer buffer(&encoded);
      buffer.open(QIODevice::WriteOnly);
      test_image.save(&buffer, "JPG", 90);
      jpeg[camera].assign(encoded.begin(), encoded.end());
    }
    prism::VideoMeta metadata;
    metadata.valid = true;
    metadata.host_frame_id = 7;
    metadata.trigger_time_ns = 1780000000000500000ULL;
    metadata.exposure_us = {200u, 250u, 500u, 1000u};
    // Other model fixtures below reuse the standard metadata.
    auto first_metadata = metadata;
    if (mono) first_metadata.exposure_us = {30u, 31u, 40u, 49u};
    prism::VideoMeta unsynced_metadata = first_metadata;
    unsynced_metadata.host_frame_id = 6;
    unsynced_metadata.trigger_time_ns = 0;
    recorder.appendFrameSet(6, 0, unsynced_metadata, jpeg);
    recorder.appendFrameSet(
        7, 1780000000000500ULL, first_metadata, jpeg);
    prism::VideoMeta second_metadata = metadata;
    second_metadata.host_frame_id = 8;
    second_metadata.trigger_time_ns = 1780000000033833000ULL;
    second_metadata.exposure_us = {50u, 10000u, 500000u, 995000u};
    recorder.appendFrameSet(
        8, 1780000000033833ULL, second_metadata, jpeg);
    prism::LidarPointBatch lidar;
    lidar.model = prism::LidarModel::Mid360S;
    lidar.device_type = 35u;
    lidar.time_type = 1u;
    lidar.batch_id = 9u;
    lidar.timestamp_raw = 1780000000000700000ULL;
    lidar.timestamp_utc_us = 1780000000000700ULL;
    lidar.time_interval_100ns = 100u;
    lidar.flags = 0x03u;
    lidar.timestamp_synced = true;
    lidar.tai_offset_applied = true;
    lidar.points.push_back(
        prism::LidarPoint{1000, -2000, 3000, 77u, 4u});
    lidar.points.push_back(
        prism::LidarPoint{-4000, 5000, 6000, 88u, 5u});
    prism::LidarPointBatch unsynced_lidar = lidar;
    unsynced_lidar.flags = 0u;
    unsynced_lidar.timestamp_synced = false;
    unsynced_lidar.tai_offset_applied = false;
    unsynced_lidar.timestamp_utc_us = 0;
    recorder.appendLidar(unsynced_lidar);
    recorder.appendLidar(lidar);
    prism::LidarImuSample lidar_imu;
    lidar_imu.model = prism::LidarModel::Mid360S;
    lidar_imu.device_type = 35u;
    lidar_imu.time_type = 1u;
    lidar_imu.sample_id = 10u;
    lidar_imu.timestamp_raw_ns = 1780000000000800000ULL;
    lidar_imu.timestamp_utc_us = 1780000000000800ULL;
    lidar_imu.timestamp_synced = true;
    lidar_imu.tai_offset_applied = true;
    lidar_imu.accel_m_s2 = {0.1f, -0.2f, 9.7f};
    lidar_imu.gyro_rad_s = {0.01f, -0.02f, 0.03f};
    prism::LidarImuSample unsynced_lidar_imu = lidar_imu;
    unsynced_lidar_imu.timestamp_synced = false;
    unsynced_lidar_imu.tai_offset_applied = false;
    unsynced_lidar_imu.timestamp_utc_us = 0;
    recorder.appendLidarImu(unsynced_lidar_imu);
    recorder.appendLidarImu(lidar_imu);
    const std::array<uint8_t, 6> rover_rtcm = {
        0xd3u, 0x00u, 0x00u, 0x47u, 0xeau, 0x4bu};
    prism::RoverRtcmChunkView rover_rtcm_chunk;
    rover_rtcm_chunk.version = 1u;
    rover_rtcm_chunk.sequence = 1u;
    rover_rtcm_chunk.flags = 0x01u;
    rover_rtcm_chunk.dropped_bytes = 0u;
    rover_rtcm_chunk.data = rover_rtcm.data();
    rover_rtcm_chunk.data_size = rover_rtcm.size();
    recorder.appendRoverRtcm(rover_rtcm_chunk);
    const std::array<uint8_t, 8> base_rtcm = {
        0x66u, 0x59u, 0x40u, 0x00u, 0xd3u, 0x00u, 0x00u, 0x00u};
    recorder.appendBaseRtcm(base_rtcm.data(), base_rtcm.size(),
                            std::chrono::steady_clock::now());
    const std::string gga_body = "GNGGA,120000.100,3110.00000,N,12130.00000,E,5,15,1.2,20,M,10,M,,";
    unsigned gga_checksum = 0;
    for (char c : gga_body) gga_checksum ^= static_cast<unsigned char>(c);
    std::ostringstream gga_sentence;
    gga_sentence << '$' << gga_body << '*' << std::hex << std::setw(2)
                 << std::setfill('0') << gga_checksum;
    prism::GnssObservations gnss_batch;
    gnss_batch.session = 7; gnss_batch.cursor = 1;
    gnss_batch.device_monotonic_ms = 1234;
    gnss_batch.records.push_back({1, 1234, gga_sentence.str()});
    recorder.appendGnss(gnss_batch, std::chrono::steady_clock::now());
    recorder.appendGnss(gnss_batch, std::chrono::steady_clock::now());
    recorder.appendGnss({}, std::chrono::steady_clock::now(), true);
    const DatasetRecordingSummary summary = recorder.stop();
    // Exercise the production, product-independent policy using actual writers.
    // No attached hardware is required; legacy aligned tests below still run.
    for(const auto* model:{"415RSV0","413GSV0","413GSV0-Mono","21312V0"})for(unsigned combination=0;combination<4;combination++){
      QTemporaryDir temporary;
      const auto root=toFilesystemPath(temporary.path());
      DatasetRecorder received;
      DatasetRecorder::ReceivedStreamsPolicy policy{true,combination==3,model,"fixture-serial-with-variable-length-001"};
      const auto expected_serial=policy.device_serial;
      if(policy.raw8_companion){
        for(const auto* name:{"dataset.info","imu_metadata.csv","imu0.tum","imu1.tum"}){
          // Match the production RAW writer's exact LF bytes on Windows too;
          // text-mode ofstream would translate LF to CRLF before comparison.
          std::ofstream seed(root/name,std::ios::binary);seed<<"RAW writer owned\n";
          if(!seed){std::cerr<<"cannot seed RAW-owned companion fixture\n";return 10;}
        }
        if(received.start(root,true,DatasetRecordingMode::Full,false,DatasetTimestampDomain::SensorBoardBoot,
              &error,0,false,&policy)){std::cerr<<"companion overwrite allowed\n";return 10;}
      }
      if(!temporary.isValid()||!received.start(root,false,DatasetRecordingMode::Full,false,
            DatasetTimestampDomain::SensorBoardBoot,&error,0,false,&policy)){
        std::cerr<<"received-stream start failed: "<<error<<'\n';return 10;
      }
      policy.device_serial="different-device"; // Recorder owns an immutable copy.
      if(!received.startupReady()||!received.pollError().empty()){std::cerr<<"unexpected IMU startup gate\n";return 10;}
      received.appendRoverRtcm(rover_rtcm_chunk);
      received.appendBaseRtcm(base_rtcm.data(),base_rtcm.size(),std::chrono::steady_clock::now());
      received.appendGnss(gnss_batch,std::chrono::steady_clock::now());
      if(combination){
        // Original unsynchronized/raw LiDAR time is retained, not guessed UTC.
        received.appendLidar(unsynced_lidar);received.appendLidarImu(unsynced_lidar_imu);
        auto partial=jpeg;for(unsigned c=1;c<4;c++)partial[c].clear();
        received.appendFrameSet(7,1780000000000500ULL,metadata,partial);
      }
      if(combination==2||combination==3){
        auto late=imu1;late.timestamp_synced=false;late.sample_id=65535;late.timestamp_us=100;
        received.appendImu(late);late.sample_id=0;late.timestamp_us=1350;received.appendImu(late);
      }
      const auto got=received.stop();
      if(!got.success||got.rover_rtcm_byte_count!=rover_rtcm.size()||got.base_rtcm_byte_count!=base_rtcm.size()||
          got.image_count[0]!=(combination?1u:0u)||got.image_count[1]||
          got.lidar_batch_count!=(combination?1u:0u)||got.lidar_imu_sample_count!=(combination?1u:0u)||
          got.sample_count[0]||got.sample_count[1]!=(combination==2?2u:0u)||got.unsyncedDropCount()){
        std::cerr<<"all-received policy failed model="<<model<<" case="<<combination<<" error="<<got.error<<'\n';return 10;
      }
      QFile metadata_file(fromFilesystemPath(root/(policy.raw8_companion?"streams.info":"dataset.info")));
      if(!metadata_file.open(QIODevice::ReadOnly)){std::cerr<<"missing recording manifest\n";return 10;}
      const auto saved_manifest=metadata_file.readAll();
      if(!saved_manifest.contains(QByteArray("device_model=") + model + "\n")||
          !saved_manifest.contains("recording_stream_policy=all-received\n")||
          !saved_manifest.contains(QByteArray::fromStdString("device_serial="+expected_serial+"\n"))){
        std::cerr<<"received policy not persisted\n";return 10;
      }
      if(policy.raw8_companion){
        QFile owned(fromFilesystemPath(root/"imu_metadata.csv"));
        if(!owned.open(QIODevice::ReadOnly)||owned.readAll()!=QByteArray("RAW writer owned\n")){
          std::cerr<<"companion overwrote RAW IMU\n";return 10;
        }
      }
    }
    std::cout<<"all-received recording policy: PASS (4 models x4 stream combinations)\n";
    {
      QTemporaryDir temporary;
      const auto root = toFilesystemPath(temporary.path());
      DatasetRecorder received;
      DatasetRecorder::ReceivedStreamsPolicy policy{true, false, fixture_policy.device_model, {}};
      if (!temporary.isValid() || !received.start(root, false, DatasetRecordingMode::Full,
          false, DatasetTimestampDomain::SensorBoardBoot, &error, 0, false, &policy)) return 10;
      auto sample = imu1;
      sample.timestamp_synced = false; sample.timestamp_us = 100; sample.sample_id = 1;
      received.appendImu(sample);
      auto partial = jpeg; for (unsigned c = 1; c < 4; ++c) partial[c].clear();
      received.appendFrameSet(7, 1780000000000500ULL, first_metadata, partial);
      received.appendLidar(unsynced_lidar);
      received.appendLidarImu(unsynced_lidar_imu);
      if (!received.stop().success) return 10;
      for (const auto format : {prism_viewer::dataset::RosbagFormat::Ros1,
                                prism_viewer::dataset::RosbagFormat::Ros2}) {
        const auto result = prism_viewer::dataset::exportDatasetToRosbag(root,
            root / (format == prism_viewer::dataset::RosbagFormat::Ros1 ? "received.bag" : "received.rosbag2"),
            format, false);
        if (!result.success || !result.synchronization_not_asserted || result.camera_messages != 1 ||
            result.imu_messages != 1 || result.lidar_points != unsynced_lidar.points.size() ||
            result.lidar_imu_messages != 1) {
          std::cerr << "actual all-received recorder bag export failed: " << result.error << '\n'; return 10;
        }
      }
    }
    const auto recorded_identity = prism_viewer::dataset::readDatasetIdentity(test_root);
    if (recorded_identity.defaulted || recorded_identity.model != (mono ? "413GSV0-Mono" : "413GSV0")) {
      std::cerr << "Recorder did not write its model\n";
      return 10;
    }
    {
      std::ifstream gnss_file(test_root / "gnss_receiver.csv");
      std::string header, row, extra;
      if (!std::getline(gnss_file, header) || !std::getline(gnss_file, row) ||
          row.find("FLOAT") == std::string::npos || std::getline(gnss_file, extra)) {
        std::cerr << "GNSS recording integration/dedup/final drain failed\n";
        return 10;
      }
    }
    std::array<std::vector<DatasetImageEntry>, 4> loaded_images;
    bool browser_load_ok = true;
    if (!test_imu_only) {
      for (size_t camera = 0; camera < loaded_images.size(); ++camera) {
        browser_load_ok =
            browser_load_ok &&
            loadDatasetImageIndex(
                test_root, camera, &loaded_images[camera], &error) &&
            loaded_images[camera].size() == 2 &&
            loaded_images[camera][0].timestamp_us == 1780000000000500ULL &&
            loaded_images[camera][0].exposure_us ==
                first_metadata.exposure_us[camera] &&
            !loadDatasetImage(loaded_images[camera][0]).isNull() &&
            loaded_images[camera][1].timestamp_us ==
                1780000000033833ULL &&
            loaded_images[camera][1].exposure_us ==
                second_metadata.exposure_us[camera] &&
            !loadDatasetImage(loaded_images[camera][1]).isNull();
        if (mono && browser_load_ok) {
          const auto frame = loadDatasetImage(loaded_images[camera][0]);
          const auto preview = decodePreviewJpeg(jpeg[camera], QSize(640, 512));
          browser_load_ok = frame.size() == QSize(1280, 1024) && frame.allGray() &&
              preview.size() == QSize(640, 512) && preview.allGray() &&
              frame.pixel(0, 0) == preview.pixel(0, 0);
        }
      }
    }
    const TumFileSummary loaded_imu0 =
        summarizeTumFile(test_root / "imu0.tum");
    const TumFileSummary loaded_imu1 =
        summarizeTumFile(test_root / "imu1.tum");
    const TumFileSummary loaded_lidar =
        summarizeTumFile(test_root / "lidar.tum");
    const TumFileSummary loaded_lidar_imu =
        summarizeTumFile(test_root / "lidar_imu.tum");
    const auto firstDataLine = [](const std::filesystem::path& path) {
      std::ifstream input(path);
      for (std::string line; std::getline(input, line);) {
        if (!line.empty() && line[0] != '#') return line;
      }
      return std::string();
    };
    const auto firstCsvDataLine = [](const std::filesystem::path& path) {
      std::ifstream input(path);
      bool header_seen = false;
      for (std::string line; std::getline(input, line);) {
        if (line.empty() || line[0] == '#') continue;
        if (!header_seen) {
          header_seen = true;
          continue;
        }
        return line;
      }
      return std::string();
    };
    const auto binaryEquals = [](const std::filesystem::path& path,
                                 const auto& expected) {
      std::ifstream input(path, std::ios::in | std::ios::binary);
      const std::vector<uint8_t> actual(
          (std::istreambuf_iterator<char>(input)),
          std::istreambuf_iterator<char>());
      return !input.bad() && actual.size() == expected.size() &&
             std::equal(actual.begin(), actual.end(), expected.begin());
    };
    const bool raw_rtcm_files_ok =
        binaryEquals(test_root / "rover_rtcm.bin", rover_rtcm) &&
        binaryEquals(test_root / "base_rtcm.bin", base_rtcm) &&
        firstCsvDataLine(test_root / "rover_rtcm.csv").find(
            ",0,6,1,0") != std::string::npos &&
        firstCsvDataLine(test_root / "base_rtcm.csv").find(
            ",0,8") != std::string::npos;
    bool lidar_v6_source_ok = test_imu_only;
    if (!test_imu_only) {
      std::istringstream parser(firstDataLine(test_root / "lidar.tum"));
      std::string timestamp;
      std::string container;
      uint64_t offset = 0;
      uint64_t byte_size = 0;
      uint64_t point_count = 0;
      uint32_t model = 0;
      uint32_t device_type = 0;
      uint32_t time_type = 0;
      uint32_t batch_id = 0;
      uint64_t timestamp_raw = 0;
      uint32_t time_interval_100ns = 0;
      uint32_t timestamp_synced = 0;
      uint32_t tai_offset_applied = 0;
      std::string trailing;
      lidar_v6_source_ok =
          static_cast<bool>(
              parser >> timestamp >> container >> offset >> byte_size >>
              point_count >> model >> device_type >> time_type >> batch_id >>
              timestamp_raw >> time_interval_100ns >> timestamp_synced >>
              tai_offset_applied) &&
          !(parser >> trailing) && timestamp == "1780000000.000700" &&
          time_interval_100ns == 100u && timestamp_synced == 1u &&
          tai_offset_applied == 1u;
    }
    std::istringstream lidar_imu_parser(
        firstDataLine(test_root / "lidar_imu.tum"));
    std::array<std::string, 7> lidar_imu_values;
    uint32_t lidar_imu_model = 0;
    uint32_t lidar_imu_device_type = 0;
    uint32_t lidar_imu_time_type = 0;
    uint32_t lidar_imu_sample_id = 0;
    uint64_t lidar_imu_timestamp_raw = 0;
    uint32_t lidar_imu_timestamp_synced = 0;
    uint32_t lidar_imu_tai_offset_applied = 0;
    std::string lidar_imu_trailing;
    bool lidar_imu_v6_source_ok = true;
    for (auto& value : lidar_imu_values) {
      lidar_imu_v6_source_ok =
          lidar_imu_v6_source_ok && static_cast<bool>(lidar_imu_parser >> value);
    }
    lidar_imu_v6_source_ok =
        lidar_imu_v6_source_ok &&
        static_cast<bool>(lidar_imu_parser >> lidar_imu_model >>
                          lidar_imu_device_type >> lidar_imu_time_type >>
                          lidar_imu_sample_id >> lidar_imu_timestamp_raw >>
                          lidar_imu_timestamp_synced >>
                          lidar_imu_tai_offset_applied) &&
        !(lidar_imu_parser >> lidar_imu_trailing) &&
        lidar_imu_values[0] == "1780000000.000800" &&
        lidar_imu_timestamp_synced == 1u &&
        lidar_imu_tai_offset_applied == 1u;
    std::vector<std::string> time_sync_rows;
    std::string time_sync_header;
    {
      std::ifstream input(test_root / "time_sync.csv");
      for (std::string line; std::getline(input, line);) {
        if (line.empty() || line.front() == '#') continue;
        if (time_sync_header.empty()) {
          time_sync_header = line;
        } else {
          time_sync_rows.push_back(line);
        }
      }
    }
    const bool time_sync_file_ok =
        time_sync_header ==
            "sample_index,recording_elapsed_us,host_receive_unix_us,"
            "rk_system_time_us,device_info_version,sensor_board_online,"
            "sensor_board_time_synced,time_sync_provider,"
            "time_sync_provider_name,imu_time_synced_mask,"
            "sensor_board_error_flags" &&
        time_sync_rows.size() == 3u &&
        time_sync_rows[0].find(",1,1,2,GPS,3,0") != std::string::npos &&
        time_sync_rows[1].find(",1,1,1,Host via Sensor Board,3,0") !=
            std::string::npos &&
        time_sync_rows[2].find(",1,1,2,GPS,3,0") != std::string::npos;
    browser_load_ok =
        browser_load_ok && !std::filesystem::exists(test_root / "gps_rtk.csv") &&
        loaded_imu0.rows == 1 &&
        loaded_imu0.first_timestamp_us == 1780000000000000ULL &&
        loaded_imu1.rows == 1 &&
        loaded_imu1.first_timestamp_us == 1780000000000100ULL &&
        loaded_lidar_imu.rows == 1 &&
        loaded_lidar_imu.first_timestamp_us == 1780000000000800ULL &&
        summary.rover_rtcm_batch_count == 1u &&
        summary.rover_rtcm_byte_count == rover_rtcm.size() &&
        summary.rover_rtcm_agent_dropped_bytes == 0u &&
        summary.base_rtcm_batch_count == 1u &&
        summary.base_rtcm_byte_count == base_rtcm.size() &&
        raw_rtcm_files_ok &&
        summary.time_sync_sample_count == 3u &&
        summary.time_sync_transition_count == 2u && time_sync_file_ok;
    bool auxiliary_streams_ok = true;
    if (test_imu_only) {
      auxiliary_streams_ok = loaded_lidar.rows == 0 &&
                             !std::filesystem::exists(test_root / "lidar.tum") &&
                             summary.lidar_batch_count == 0 &&
                             summary.lidar_point_count == 0 &&
                             summary.lidar_imu_sample_count == 1 &&
                             std::all_of(
                                 summary.image_count.begin(),
                                 summary.image_count.end(),
                                 [](uint64_t count) { return count == 0; });
      for (size_t camera = 0; camera < loaded_images.size(); ++camera) {
        auxiliary_streams_ok =
            auxiliary_streams_ok &&
            !std::filesystem::exists(
                test_root / ("cam" + std::to_string(camera) + ".tum"));
      }
      auxiliary_streams_ok =
          auxiliary_streams_ok &&
          !std::filesystem::exists(test_root / "camera-data-0000.bin") &&
          !std::filesystem::exists(test_root / "lidar-data-0000.bin");
    } else {
      auxiliary_streams_ok =
          loaded_lidar.rows == 1 &&
          loaded_lidar.first_timestamp_us == 1780000000000700ULL &&
          summary.lidar_batch_count == 1 &&
          summary.lidar_point_count == 2 &&
          summary.lidar_imu_sample_count == 1 &&
          std::all_of(summary.image_count.begin(), summary.image_count.end(),
                      [](uint64_t count) { return count == 2; });
    }
    bool manifest_mode_ok = false;
    bool manifest_complete_ok = false;
    bool manifest_time_domain_ok = false;
    bool manifest_epoch_ok = false;
    bool manifest_alignment_ok = false;
    bool manifest_rover_rtcm_ok = false;
    bool manifest_base_rtcm_ok = false;
    bool manifest_time_sync_ok = false;
    bool manifest_time_sync_count_ok = false;
    bool manifest_time_sync_transition_ok = false;
    std::array<bool, 6> manifest_unsynced_drop_fields{};
    const std::array<std::string, 6> expected_unsynced_drop_fields = {
        "unsynced_imu0_samples_dropped=1",
        "unsynced_imu1_samples_dropped=1",
        std::string("unsynced_camera_frame_sets_dropped=") +
            (test_imu_only ? "0" : "1"),
        std::string("unsynced_lidar_batches_dropped=") +
            (test_imu_only ? "0" : "1"),
        std::string("unsynced_lidar_points_dropped=") +
            (test_imu_only ? "0" : "2"),
        "unsynced_lidar_imu_samples_dropped=1"};
    std::ifstream manifest(test_root / "dataset.info");
    const std::string expected_mode =
        test_imu_only ? "recording_mode=imu-only" : "recording_mode=full";
    for (std::string line; std::getline(manifest, line);) {
      manifest_mode_ok = manifest_mode_ok || line == expected_mode;
      manifest_complete_ok = manifest_complete_ok || line == "complete=1";
      manifest_time_domain_ok = manifest_time_domain_ok ||
                                line == "time_domain=rk-clock-realtime";
      manifest_epoch_ok =
          manifest_epoch_ok || line == "timestamp_epoch=unix";
      manifest_alignment_ok = manifest_alignment_ok ||
                              line == "alignment=common-device-time-domain";
      manifest_rover_rtcm_ok =
          manifest_rover_rtcm_ok ||
          line == "rover_rtcm_storage=raw-rtcm3-v1";
      manifest_base_rtcm_ok =
          manifest_base_rtcm_ok ||
          line == "base_rtcm_storage=raw-rtcm-v1";
      manifest_time_sync_ok =
          manifest_time_sync_ok || line == "time_sync_storage=csv-v1";
      manifest_time_sync_count_ok =
          manifest_time_sync_count_ok || line == "time_sync_samples=3";
      manifest_time_sync_transition_ok =
          manifest_time_sync_transition_ok ||
          line == "time_sync_provider_transitions=2";
      for (size_t field = 0; field < expected_unsynced_drop_fields.size();
           ++field) {
        manifest_unsynced_drop_fields[field] =
            manifest_unsynced_drop_fields[field] ||
            line == expected_unsynced_drop_fields[field];
      }
    }
    const bool manifest_unsynced_drops_ok = std::all_of(
        manifest_unsynced_drop_fields.begin(),
        manifest_unsynced_drop_fields.end(), [](bool found) { return found; });
    const bool mode_ok =
        summary.mode == (test_imu_only ? DatasetRecordingMode::ImuOnly
                                       : DatasetRecordingMode::Full);
    const DatasetValidationResult recorded_validation =
        validatePrismDataset(test_root);
    const bool recorded_validation_ok =
        recorded_validation.valid && recorded_validation.errorCount() == 0u;
    const bool recorded_raw_rtcm_ok =
        recorded_validation.rover_rtcm_present &&
        recorded_validation.rover_rtcm_batches == 1u &&
        recorded_validation.rover_rtcm_bytes == rover_rtcm.size() &&
        recorded_validation.rover_rtcm_agent_dropped_bytes == 0u &&
        recorded_validation.base_rtcm_present &&
        recorded_validation.base_rtcm_batches == 1u &&
        recorded_validation.base_rtcm_bytes == base_rtcm.size();

    // Exercise the complementary file set as well. A capture started without
    // LiDAR must not leave an empty point index, LiDAR IMU stream, or manifest
    // claim behind, even if stale/unexpected LiDAR callbacks are presented to
    // the recorder during the test.
    const std::filesystem::path no_lidar_root = test_root / "without-lidar";
    DatasetRecorder no_lidar_recorder;
    std::string no_lidar_error;
    bool no_lidar_ok = no_lidar_recorder.start(
        no_lidar_root, true,
        test_imu_only ? DatasetRecordingMode::ImuOnly
                      : DatasetRecordingMode::Full,
        false, DatasetTimestampDomain::UnixUtc, &no_lidar_error);
    DatasetRecordingSummary no_lidar_summary;
    if (no_lidar_ok) {
      no_lidar_recorder.appendTimeSync(
          time_sync_info, communication::TimeSyncProvider::RkPtp, 0u);
      warmRecorder(no_lidar_recorder, imu0.timestamp_us, 3);
      no_lidar_recorder.appendImu(imu0);
      no_lidar_recorder.appendImu(imu1);
      no_lidar_recorder.appendFrameSet(
          7, 1780000000000500ULL, metadata, jpeg);
      no_lidar_recorder.appendLidar(lidar);
      no_lidar_recorder.appendLidarImu(lidar_imu);
      no_lidar_summary = no_lidar_recorder.stop();
      no_lidar_ok =
          no_lidar_summary.success &&
          no_lidar_summary.sample_count[0] == 1 &&
          no_lidar_summary.sample_count[1] == 1 &&
          no_lidar_summary.lidar_batch_count == 0 &&
          no_lidar_summary.lidar_point_count == 0 &&
          no_lidar_summary.lidar_imu_sample_count == 0 &&
          !std::filesystem::exists(no_lidar_root / "lidar.tum") &&
          !std::filesystem::exists(no_lidar_root / "lidar_imu.tum") &&
          !std::filesystem::exists(no_lidar_root / "lidar-data-0000.bin");
      for (size_t camera = 0; camera < loaded_images.size(); ++camera) {
        const bool camera_index_exists = std::filesystem::is_regular_file(
            no_lidar_root / ("cam" + std::to_string(camera) + ".tum"));
        no_lidar_ok =
            no_lidar_ok &&
            camera_index_exists == !test_imu_only &&
            no_lidar_summary.image_count[camera] ==
                (test_imu_only ? 0u : 1u);
      }
      bool manifest_lidar_none = false;
      bool manifest_lidar_imu_none = false;
      std::ifstream no_lidar_manifest(no_lidar_root / "dataset.info");
      for (std::string line; std::getline(no_lidar_manifest, line);) {
        manifest_lidar_none =
            manifest_lidar_none || line == "lidar_storage=none";
        manifest_lidar_imu_none =
            manifest_lidar_imu_none || line == "lidar_imu_storage=none";
      }
      no_lidar_ok = no_lidar_ok && manifest_lidar_none &&
                    manifest_lidar_imu_none;
      no_lidar_ok =
          no_lidar_ok && validatePrismDataset(no_lidar_root).valid;
    }
    const bool expected_full_unsynced_drops =
        test_imu_only ||
        (summary.unsynced_camera_frame_sets_dropped == 1 &&
         summary.unsynced_lidar_batches_dropped == 1 &&
         summary.unsynced_lidar_points_dropped == 2);
    const bool strict_time_drop_counts_ok =
        summary.unsynced_imu_samples_dropped[0] == 1 &&
        summary.unsynced_imu_samples_dropped[1] == 1 &&
        summary.unsynced_lidar_imu_samples_dropped == 1 &&
        expected_full_unsynced_drops;

    const bool writer_queue_order_ok =
        shouldTakeFrameJob(true, false, 300, 0) &&
        !shouldTakeFrameJob(false, true, 0, 100) &&
        shouldTakeFrameJob(true, true, 100, 200) &&
        shouldTakeFrameJob(true, true, 100, 100) &&
        !shouldTakeFrameJob(true, true, 300, 200);

    // A board with one present onboard IMU is sufficient. The other index remains
    // present but empty so stream identity is stable for readers/exporters.
    const std::filesystem::path single_imu_root =
        test_root / "single-synced-imu";
    DatasetRecorder single_imu_recorder;
    std::string single_imu_error;
    bool single_imu_ok = single_imu_recorder.start(
        single_imu_root, true, DatasetRecordingMode::ImuOnly, false,
        DatasetTimestampDomain::UnixUtc, &single_imu_error, 1);
    if (single_imu_ok) {
      single_imu_recorder.appendTimeSync(
          time_sync_info, communication::TimeSyncProvider::RkPtp, 0u);
      warmRecorder(single_imu_recorder, imu0.timestamp_us, 1);
      single_imu_recorder.appendImu(imu0);
      single_imu_recorder.appendImu(unsynced_imu1);
      const DatasetRecordingSummary single_imu_summary =
          single_imu_recorder.stop();
      const DatasetValidationResult single_imu_validation =
          validatePrismDataset(single_imu_root);
      single_imu_ok = single_imu_summary.success &&
                      single_imu_summary.sample_count[0] == 1u &&
                      single_imu_summary.sample_count[1] == 0u &&
                      single_imu_summary.unsynced_imu_samples_dropped[1] ==
                          1u &&
                      single_imu_validation.valid;
    }

    // XT32 has no built-in IMU. Exercise the actual Viewer writer, not only
    // the portable serializer, and ensure it completes and remains readable.
    {
      const auto xt_root = test_root / "xt32";
      DatasetRecorder xt_recorder;
      std::string xt_error;
      if (!xt_recorder.start(xt_root, true, DatasetRecordingMode::Full, true,
                            DatasetTimestampDomain::UnixUtc, &xt_error, 3, false)) {
        std::cerr << "XT32 recorder start: " << xt_error << '\n'; return 23;
      }
      xt_recorder.appendTimeSync(time_sync_info, communication::TimeSyncProvider::Gps, 0u);
      warmRecorder(xt_recorder, imu0.timestamp_us, 3);
      xt_recorder.appendImu(imu0);xt_recorder.appendImu(imu1);
      xt_recorder.appendFrameSet(7,1780000000000500ULL,metadata,jpeg);
      auto xt = lidar;
      xt.version=3;xt.model=prism::LidarModel::Xt32;xt.time_interval_100ns=0;
      xt.points[0].ring=0;xt.points[0].offset_ns=-344000;xt.points[0].return_id=1;
      xt.points[1].ring=31;xt.points[1].offset_ns=52872;xt.points[1].return_id=2;
      xt_recorder.appendLidar(xt);
      const auto xt_summary=xt_recorder.stop();
      DatasetPlaybackData xt_data;
      std::vector<prism_viewer::dataset::DatasetPlaybackLidarPoint> xt_points;
      if (!xt_summary.success || !validatePrismDataset(xt_root).valid ||
          std::filesystem::exists(xt_root / "lidar_imu.tum") ||
          !loadDatasetPlaybackData(xt_root,{},&xt_data,&xt_error) || xt_data.lidar_batches.size()!=1 ||
          !loadDatasetLidarPoints(xt_data.lidar_batches[0],&xt_points,&xt_error) ||
          xt_points.size()!=2 || xt_points[0].offset_ns!=-344000 || xt_points[1].ring!=31) {
        std::cerr << "XT32 recorder round trip failed: " << xt_error << '\n'; return 23;
      }
    }

    // A recording that receives only unsynchronized samples is explicitly
    // unusable; it must not report success merely because empty files were
    // flushed without an I/O error.
    const std::filesystem::path unsynced_only_root =
        test_root / "unsynced-only";
    DatasetRecorder unsynced_only_recorder;
    std::string unsynced_only_error;
    bool unsynced_only_fails = unsynced_only_recorder.start(
        unsynced_only_root, true, DatasetRecordingMode::ImuOnly, false,
        DatasetTimestampDomain::UnixUtc, &unsynced_only_error);
    if (unsynced_only_fails) {
      time_sync_info.sensor_board_time_synced = false;
      time_sync_info.imu_time_synced_mask = 0u;
      unsynced_only_recorder.appendTimeSync(
          time_sync_info, communication::TimeSyncProvider::Unsynced, 0u);
      unsynced_only_recorder.appendImu(unsynced_imu0);
      unsynced_only_recorder.appendImu(unsynced_imu1);
      const DatasetRecordingSummary unsynced_only_summary =
          unsynced_only_recorder.stop();
      bool incomplete_manifest_ok = false;
      std::ifstream incomplete_manifest(unsynced_only_root / "dataset.info");
      for (std::string line; std::getline(incomplete_manifest, line);) {
        incomplete_manifest_ok =
            incomplete_manifest_ok || line == "complete=0";
      }
      unsynced_only_fails =
          !unsynced_only_summary.success &&
          unsynced_only_summary.sample_count[0] == 0 &&
          unsynced_only_summary.sample_count[1] == 0 &&
          unsynced_only_summary.unsynced_imu_samples_dropped[0] == 1 &&
          unsynced_only_summary.unsynced_imu_samples_dropped[1] == 1 &&
          unsynced_only_summary.error.find("contains no synchronized") !=
              std::string::npos &&
          incomplete_manifest_ok;
    }

    // Without external PPS/NMEA, the Sensor Board boot timeline is still a
    // valid common sensor time domain. Small boot-relative timestamps must be
    // recorded, validated, and kept distinct from Unix UTC datasets.
    const std::filesystem::path internal_time_root =
        test_root / "sensor-board-boot-time";
    DatasetRecorder internal_time_recorder;
    std::string internal_time_error;
    bool internal_time_ok = internal_time_recorder.start(
        internal_time_root, true, DatasetRecordingMode::ImuOnly, false,
        DatasetTimestampDomain::SensorBoardBoot, &internal_time_error, 1);
    if (internal_time_ok) {
      time_sync_info.sensor_board_time_synced = true;
      time_sync_info.imu_time_synced_mask = 0x03u;
      internal_time_recorder.appendTimeSync(
          time_sync_info,
          communication::TimeSyncProvider::SensorBoardInternal, 1000000u);
      prism::ImuSample internal_imu = imu0;
      internal_imu.timestamp_us = 1000000u;
      warmRecorder(internal_time_recorder, internal_imu.timestamp_us, 1);
      internal_time_recorder.appendImu(internal_imu);
      const DatasetRecordingSummary internal_summary =
          internal_time_recorder.stop();
      const DatasetValidationResult internal_validation =
          validatePrismDataset(internal_time_root);
      internal_time_ok =
          internal_summary.success && internal_summary.sample_count[0] == 1u &&
          internal_validation.valid &&
          internal_validation.time_domain == "sensor-board-clock" &&
          internal_validation.timestamp_epoch == "boot" &&
          internal_validation.onboard_imus[0].first_timestamp_us == 1000000u;
    }

    const std::filesystem::path domain_change_root =
        test_root / "time-domain-change";
    DatasetRecorder domain_change_recorder;
    std::string domain_change_error;
    bool domain_change_fails = domain_change_recorder.start(
        domain_change_root, true, DatasetRecordingMode::ImuOnly, false,
        DatasetTimestampDomain::SensorBoardBoot, &domain_change_error);
    if (domain_change_fails) {
      domain_change_recorder.appendTimeSync(
          time_sync_info,
          communication::TimeSyncProvider::SensorBoardInternal, 1000000u);
      domain_change_recorder.appendTimeSync(
          time_sync_info, communication::TimeSyncProvider::Gps,
          1780000000000000ULL);
      const DatasetRecordingSummary domain_change_summary =
          domain_change_recorder.stop();
      domain_change_fails =
          !domain_change_summary.success &&
          domain_change_summary.error.find("time domain changed") !=
              std::string::npos;
    }
    // A later FSYNC regression must not be repaired or hidden by warming again.
    DatasetRecorder regression_recorder;
    bool regression_fails = regression_recorder.start(test_root / "late-regression", true,
        DatasetRecordingMode::ImuOnly, false, DatasetTimestampDomain::UnixUtc, &error, 1);
    if (regression_fails) {
      regression_recorder.appendTimeSync(time_sync_info, communication::TimeSyncProvider::Gps, 0);
      warmRecorder(regression_recorder, imu0.timestamp_us, 1);
      regression_recorder.appendImu(imu0);
      auto backwards = imu0;
      backwards.timestamp_us -= 12;
      regression_recorder.appendImu(backwards);
      const auto failed = regression_recorder.stop();
      regression_fails = !failed.success && failed.sample_count[0] == 1 &&
          failed.error.find("backwards") != std::string::npos;
      std::ifstream diagnostics(test_root / "late-regression" / "imu_metadata.csv");
      bool rejected = false;
      for (std::string row; std::getline(diagnostics, row);)
        rejected = rejected || row.find("rejected,0,") == 0;
      regression_fails = regression_fails && rejected;
    }
    bool queue_oldest_ok=true;
    if(!test_imu_only)for(bool byte_limit:{false,true}){
      std::atomic<bool> entered{false},released{false};
      uint64_t payload=0;for(const auto& image:jpeg)payload+=image.size();
      const uint64_t limit=byte_limit?2*payload+32:128ull*1024*1024;
      DatasetRecorder pressure(byte_limit?256:2,limit,[&]{
        entered=true;const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while(!released){if(std::chrono::steady_clock::now()>deadline)throw std::runtime_error("queue fixture timed out");
          std::this_thread::sleep_for(std::chrono::milliseconds(1));}
      });
      const auto root=test_root/(byte_limit?"oldest-bytes":"oldest-frames");
      bool ok=pressure.start(root,true,DatasetRecordingMode::Full,true,DatasetTimestampDomain::UnixUtc,&error,1,true);
      if(ok){
        pressure.appendTimeSync(time_sync_info,communication::TimeSyncProvider::Gps,0);
        warmRecorder(pressure,imu0.timestamp_us,1);pressure.appendImu(imu0);
        auto send=[&](unsigned id,const std::array<std::vector<uint8_t>,4>& images){auto m=metadata;
          m.host_frame_id=id;m.trigger_time_ns=(imu0.timestamp_us+id*100000)*1000;
          pressure.appendFrameSet(id,m.trigger_time_ns/1000,m,images);};
        send(1,jpeg);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(!entered&&std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(1));
        ok=entered;
        pressure.appendLidarImu(lidar_imu);
        pressure.appendLidar(lidar);
        for(unsigned id=2;id<=5;++id)send(id,jpeg);
        if(byte_limit){auto oversized=jpeg;oversized[0].resize(size_t(limit)+1);send(6,oversized);}
        released=true;
        const auto result=pressure.stop();
        const auto drops=byte_limit?3u:2u;
        const auto validation=validatePrismDataset(root);
        if(!validation.valid)for(const auto& issue:validation.issues)
          std::cerr<<root<<": "<<issue.file<<":"<<issue.line<<" "<<issue.message<<'\n';
        ok=ok&&result.success&&!result.camera_loss.warning().isEmpty()&&validation.valid&&result.image_count==std::array<uint64_t,4>{3,3,3,3}&&
            result.dropped_frame_sets==drops&&result.sample_count[0]==1&&result.lidar_batch_count==1&&result.lidar_imu_sample_count==1;
        std::ifstream info(root/"dataset.info");std::string text{std::istreambuf_iterator<char>(info),{}};
        ok=ok&&text.find("dropped_frames_total="+std::to_string(4*drops)+"\n")!=std::string::npos&&
            text.find("camera0_dropped="+std::to_string(drops)+"\n")!=std::string::npos&&
            text.find("frames_complete=0\n")!=std::string::npos;
        for(unsigned c=0;c<4;++c){std::ifstream index(root/("cam"+std::to_string(c)+".tum"));
          std::vector<std::string> rows;for(std::string line;std::getline(index,line);)if(!line.empty()&&line[0]!='#')rows.push_back(line);
          ok=ok&&rows.size()==3;
          if(rows.size()==3)for(size_t i=0;i<3;++i){std::ostringstream expected;
            const auto t=imu0.timestamp_us+(i==0?1:i==1?4:5)*100000;
            expected<<t/1000000<<'.'<<std::setw(6)<<std::setfill('0')<<t%1000000;
            ok=ok&&rows[i].find(expected.str()+" ")==0;}
        }
      }
      released=true;queue_oldest_ok=queue_oldest_ok&&ok;
    }
    std::cout<<"camera_queue_oldest="<<(queue_oldest_ok?"PASS":"FAIL")<<'\n';
    const bool success = queue_oldest_ok && regression_fails && summary.success && mode_ok && manifest_mode_ok &&
                         manifest_complete_ok &&
                         manifest_time_domain_ok && manifest_epoch_ok &&
                         manifest_alignment_ok &&
                         manifest_rover_rtcm_ok && manifest_base_rtcm_ok &&
                         manifest_time_sync_ok &&
                         manifest_time_sync_count_ok &&
                         manifest_time_sync_transition_ok &&
                         manifest_unsynced_drops_ok &&
                         strict_time_drop_counts_ok && lidar_v6_source_ok &&
                         lidar_imu_v6_source_ok && writer_queue_order_ok &&
                         single_imu_ok && unsynced_only_fails &&
                         internal_time_ok && domain_change_fails &&
                         in_progress_manifest_ok &&
                         summary.sample_count[0] == 1 &&
                         summary.sample_count[1] == 1 && browser_load_ok &&
                         auxiliary_streams_ok && no_lidar_ok &&
                         recorded_validation_ok &&
                         recorded_raw_rtcm_ok;
    std::cout << (test_imu_only ? "imu_only_recorder_self_test="
                                : "dataset_recorder_self_test=")
              << (success ? "PASS" : "FAIL")
              << " imu=" << summary.sample_count[0] << "/"
              << summary.sample_count[1] << " images="
              << summary.image_count[0] << "/" << summary.image_count[1]
              << "/" << summary.image_count[2] << "/"
              << summary.image_count[3] << " lidar="
              << summary.lidar_batch_count << "/"
              << summary.lidar_point_count << " lidar_imu="
              << summary.lidar_imu_sample_count
              << " manifest_mode=" << (manifest_mode_ok ? "PASS" : "FAIL")
              << " complete=" << (manifest_complete_ok ? "PASS" : "FAIL")
              << " rk_time="
              << (manifest_time_domain_ok ? "PASS" : "FAIL")
              << " unix_epoch=" << (manifest_epoch_ok ? "PASS" : "FAIL")
              << " alignment="
              << (manifest_alignment_ok ? "PASS" : "FAIL")
              << " raw_rtcm="
              << (recorded_raw_rtcm_ok ? "PASS" : "FAIL")
              << " time_sync="
              << (time_sync_file_ok ? "PASS" : "FAIL")
              << " unsynced_drops="
              << (strict_time_drop_counts_ok ? "PASS" : "FAIL")
              << " lidar_v6_source="
              << (lidar_v6_source_ok ? "PASS" : "FAIL")
              << " lidar_imu_v6_source="
              << (lidar_imu_v6_source_ok ? "PASS" : "FAIL")
              << " browser_load=" << (browser_load_ok ? "PASS" : "FAIL")
              << " validation="
              << (recorded_validation_ok ? "PASS" : "FAIL")
              << " no_lidar=" << (no_lidar_ok ? "PASS" : "FAIL")
              << " queue_order="
              << (writer_queue_order_ok ? "PASS" : "FAIL")
              << " single_imu=" << (single_imu_ok ? "PASS" : "FAIL")
              << " empty_strict="
              << (unsynced_only_fails ? "PASS" : "FAIL")
              << " in_progress="
              << (in_progress_manifest_ok ? "PASS" : "FAIL")
              << " error=" << summary.error << "\n";
    return success ? 0 : 11;
  }
  QSettings language_settings(QStringLiteral("DIBULI"),
                              QStringLiteral("PrismViewer"));
  QString language = qEnvironmentVariable("PRISM_VIEWER_LANG");
  if (language.isEmpty()) {
    language = language_settings.value(QStringLiteral("language")).toString();
  }
  if (language.isEmpty()) {
    common::setChineseUi(
        QLocale::system().language() == QLocale::Chinese);
  } else {
    common::setChineseUi(
        language.startsWith(QStringLiteral("zh"), Qt::CaseInsensitive));
  }
  MainWindow window;
  const int common_export_test=command_line.indexOf(QStringLiteral("--common-export-self-test"));
  if(common_export_test>=0&&common_export_test+2<command_line.size()) {
    const bool ok=window.runCommonExportSelfTest(command_line[common_export_test+1],command_line[common_export_test+2],command_line.contains(QStringLiteral("--cancel")));
    std::cout<<"common_export_ui_self_test="<<(ok?"PASS":"FAIL")<<'\n';return ok?0:37;
  }
  const int image_export_test=command_line.indexOf(QStringLiteral("--image-export-self-test"));
  if(image_export_test>=0&&image_export_test+2<command_line.size()) {
    const bool ok=window.runImageExportSelfTest(command_line[image_export_test+1],command_line[image_export_test+2],
                                                command_line.contains(QStringLiteral("--png")));
    std::cout<<"image_export_ui_self_test="<<(ok?"PASS":"FAIL")<<'\n';return ok?0:27;
  }
  if (command_line.contains(QStringLiteral("--recording-usb-self-test"))) {
    const bool success = window.runRecordingUsbSelfTest();
    std::cout << "recording_usb_ui_self_test=" << (success ? "PASS" : "FAIL") << '\n';
    return success ? 0 : 26;
  }
  const int gnss_test=command_line.indexOf(QStringLiteral("--gnss-playback-self-test"));
  if(gnss_test>=0&&gnss_test+1<command_line.size()){
    const bool ok=window.runGnssPlaybackSelfTest(command_line[gnss_test+1]);
    std::cout<<"gnss_playback_ui_self_test="<<(ok?"PASS":"FAIL")<<'\n';return ok?0:29;
  }
  const int playback_self_test = command_line.indexOf(
      QStringLiteral("--dataset-playback-self-test"));
  if (playback_self_test >= 0 &&
      playback_self_test + 1 < command_line.size()) {
    QString report;
    const bool success = window.runDatasetPlaybackSelfTest(
        command_line[playback_self_test + 1], &report);
    std::cout << "dataset_playback_ui_self_test="
              << (success ? "PASS" : "FAIL") << " "
              << report.toStdString() << "\n";
    return success ? 0 : 13;
  }
  const int performance_test=command_line.indexOf(QStringLiteral("--dataset-performance-self-test"));
  if(performance_test>=0 && performance_test+1<command_line.size()) {
    QString report;const bool ok=window.runDatasetPerformanceSelfTest(command_line[performance_test+1],&report);
    std::cout<<"dataset_performance="<<(ok?"PASS":"FAIL")<<" "<<report.toStdString()<<'\n';return ok?0:30;
  }
  if (command_line.contains(QStringLiteral("--startup-self-test"))) {
    window.show();
    app.processEvents();
    const auto* dataset_playback_button =
        window.findChild<QPushButton*>(
            QStringLiteral("datasetPlaybackButton"));
    const auto* dataset_playback_speed =
        window.findChild<QComboBox*>(
            QStringLiteral("datasetPlaybackSpeedCombo"));
    const auto* dataset_playback_position =
        window.findChild<QLabel*>(
            QStringLiteral("datasetPlaybackPositionLabel"));
    const auto* dataset_frame_slider = window.findChild<QSlider*>(
        QStringLiteral("datasetFrameSlider"));
    const auto* dataset_frame_jump_spin = window.findChild<QSpinBox*>(
        QStringLiteral("datasetFrameJumpSpin"));
    const auto* dataset_frame_jump_button = window.findChild<QPushButton*>(
        QStringLiteral("datasetFrameJumpButton"));
    const auto* lidar_imu_playback =
        window.findChild<QLabel*>(QStringLiteral("lidarImuPlaybackLabel"));
    const auto* dataset_metadata_toggle = window.findChild<QPushButton*>(
        QStringLiteral("datasetMetadataToggleButton"));
    const auto* dataset_metadata_details = window.findChild<QPlainTextEdit*>(
        QStringLiteral("datasetMetadataDetails"));
    const bool controls_ok =
        dataset_playback_button != nullptr &&
        dataset_playback_speed == nullptr &&
        dataset_playback_position != nullptr &&
        dataset_frame_slider != nullptr &&
        dataset_frame_jump_spin != nullptr &&
        dataset_frame_jump_button != nullptr &&
        lidar_imu_playback != nullptr && dataset_metadata_toggle != nullptr &&
        dataset_metadata_details != nullptr &&
        !dataset_frame_slider->isEnabled() &&
        !dataset_frame_jump_spin->isEnabled() &&
        !dataset_frame_jump_button->isEnabled() &&
        !dataset_metadata_toggle->isChecked() &&
        !dataset_metadata_details->isVisible();
    const bool success = window.isVisible() &&
        window.centralWidget() != nullptr && controls_ok;
    std::cout << "main_window_startup_self_test="
              << (success ? "PASS" : "FAIL")
              << " visible=" << (window.isVisible() ? "PASS" : "FAIL")
              << " central_widget="
              << (window.centralWidget() != nullptr ? "PASS" : "FAIL")
              << " playback_controls="
              << (controls_ok ? "PASS" : "FAIL") << "\n";
    window.close();
    app.processEvents();
    return success ? 0 : 14;
  }
  const int camera_tools_test=command_line.indexOf(QStringLiteral("--camera-tools-self-test"));
  if (camera_tools_test >= 0) {
    window.resize(command_line.contains(QStringLiteral("--compact-layout-test")) ? QSize(1200,680) : QSize(1480,940));
    window.show(); app.processEvents();
    return window.runCameraToolsSelfTest(camera_tools_test + 1 < command_line.size() &&
        !command_line[camera_tools_test + 1].startsWith(QStringLiteral("--"))
        ? command_line[camera_tools_test + 1] : QString()) ? 0 : 22;
  }
  const int grouped_preview_test=command_line.indexOf(QStringLiteral("--grouped-preview-self-test"));
  const int mixed_live_test=command_line.indexOf(QStringLiteral("--mixed-live-metadata-self-test"));
  const int mixed_recording_test=command_line.indexOf(QStringLiteral("--mixed-recording-self-test"));
  const int profile_record_test=mixed_recording_test>=0?mixed_recording_test:command_line.indexOf(QStringLiteral("--raw8-recording-self-test"));
  const int profile_live_test=mixed_live_test>=0?mixed_live_test:command_line.indexOf(QStringLiteral("--raw8-live-metadata-self-test"));
  if(profile_record_test>=0&&profile_record_test+2<command_line.size())
    return window.runProfileRecordingSelfTest(command_line[profile_record_test+1],command_line[profile_record_test+2].toUInt(),mixed_recording_test>=0)?0:21;
  if(profile_live_test>=0 && profile_live_test+1<command_line.size()) {
    window.show(); app.processEvents();
    return window.runProfileLiveMetadataSelfTest(command_line[profile_live_test+1],mixed_live_test>=0) ? 0 : 21;
  }
  if(grouped_preview_test>=0) {
    window.show();app.processEvents();
    return window.runGroupedPreviewSelfTest(grouped_preview_test+1<command_line.size()
        ?command_line[grouped_preview_test+1]:QString())?0:21;
  }
  const int camera_transfer_test = command_line.indexOf(QStringLiteral("--camera-transfer-self-test"));
  if (camera_transfer_test >= 0) {
    window.show();
    app.processEvents();
    const bool success = window.runCameraTransferSelfTest(
        camera_transfer_test + 1 < command_line.size() ? command_line[camera_transfer_test + 1] : QString());
    std::cout << "camera_transfer_ui_self_test=" << (success ? "PASS" : "FAIL") << '\n';
    return success ? 0 : 19;
  }
  if (command_line.contains(QStringLiteral("--window-layout-self-test"))) {
    window.resize(command_line.contains(QStringLiteral("--compact-layout-test"))
                      ? QSize(1200, 680) : QSize(1480, 940));
    window.show();
    app.processEvents();
    window.ensurePolished();
    if (window.centralWidget() != nullptr &&
        window.centralWidget()->layout() != nullptr) {
      window.centralWidget()->layout()->activate();
    }
    const QSize minimum =
        window.minimumSizeHint().expandedTo(window.minimumSize());
    const auto* dataset_playback_button =
        window.findChild<QPushButton*>(
            QStringLiteral("datasetPlaybackButton"));
    const auto* dataset_playback_speed =
        window.findChild<QComboBox*>(
            QStringLiteral("datasetPlaybackSpeedCombo"));
    const auto* dataset_playback_position =
        window.findChild<QLabel*>(
            QStringLiteral("datasetPlaybackPositionLabel"));
    auto* dataset_frame_label = window.findChild<QLabel*>(
        QStringLiteral("datasetFrameLabel"));
    auto* dataset_frame_slider = window.findChild<QSlider*>(
        QStringLiteral("datasetFrameSlider"));
    auto* dataset_frame_jump_spin = window.findChild<QSpinBox*>(
        QStringLiteral("datasetFrameJumpSpin"));
    auto* dataset_frame_jump_button = window.findChild<QPushButton*>(
        QStringLiteral("datasetFrameJumpButton"));
    const auto* lidar_imu_playback =
        window.findChild<QLabel*>(QStringLiteral("lidarImuPlaybackLabel"));
    auto* main_tabs =
        window.findChild<QTabWidget*>(QStringLiteral("mainTabs"));
    auto* imu_page =
        window.findChild<QWidget*>(QStringLiteral("imuPage"));
    auto* lidar_page =
        window.findChild<QWidget*>(QStringLiteral("lidarPage"));
    auto* imu_splitter =
        window.findChild<QSplitter*>(QStringLiteral("imuPlotSplitter"));
    auto* imu_acceleration_plot =
        window.findChild<prism_viewer::ui::ImuTraceView*>(QStringLiteral("imuAccelerationPlot"));
    auto* imu_gyroscope_plot =
        window.findChild<prism_viewer::ui::ImuTraceView*>(QStringLiteral("imuGyroscopePlot"));
    auto* imu_acceleration_title =
        window.findChild<QLabel*>(QStringLiteral("imuAccelerationTitle"));
    auto* imu_acceleration_legend =
        window.findChild<QLabel*>(QStringLiteral("imuAccelerationLegend"));
    auto* imu_gyroscope_title =
        window.findChild<QLabel*>(QStringLiteral("imuGyroscopeTitle"));
    auto* imu_gyroscope_legend =
        window.findChild<QLabel*>(QStringLiteral("imuGyroscopeLegend"));
    auto* lidar_splitter =
        window.findChild<QSplitter*>(QStringLiteral("lidarMainSplitter"));
    auto* lidar_sidebar =
        window.findChild<QWidget*>(QStringLiteral("lidarControlSidebar"));
    auto* lidar_cloud =
        window.findChild<QWidget*>(QStringLiteral("lidarPointCloudWidget"));
    auto* dataset_page =
        window.findChild<QWidget*>(QStringLiteral("datasetPage"));
    auto* dataset_sensor_tabs = window.findChild<QTabWidget*>(
        QStringLiteral("datasetSensorTabs"));
    auto* dataset_camera_preview = window.findChild<QWidget*>(
        QStringLiteral("datasetCameraTab"));
    auto* dataset_imu_preview = window.findChild<QWidget*>(
        QStringLiteral("datasetImuPlotWidget"));
    auto* dataset_lidar_preview = window.findChild<QWidget*>(
        QStringLiteral("datasetLidarPointCloudWidget"));
    auto* dataset_metadata_toggle = window.findChild<QPushButton*>(
        QStringLiteral("datasetMetadataToggleButton"));
    auto* dataset_metadata_details = window.findChild<QPlainTextEdit*>(
        QStringLiteral("datasetMetadataDetails"));
    const bool playback_controls_ok =
        dataset_playback_button != nullptr &&
        dataset_playback_speed == nullptr &&
        dataset_playback_position != nullptr &&
        dataset_frame_label != nullptr &&
        dataset_frame_slider != nullptr &&
        dataset_frame_jump_spin != nullptr &&
        dataset_frame_jump_button != nullptr &&
        lidar_imu_playback != nullptr &&
        dataset_metadata_toggle != nullptr &&
        dataset_metadata_details != nullptr &&
        !dataset_metadata_toggle->isChecked() &&
        !dataset_metadata_details->isVisible() &&
        !dataset_playback_button->isEnabled() &&
        dataset_frame_jump_spin->minimum() == 1 &&
        dataset_frame_jump_spin->maximum() == 1 &&
        !dataset_frame_jump_spin->isEnabled() &&
        !dataset_frame_jump_button->isEnabled();
    bool imu_layout_ok =
        main_tabs != nullptr && imu_page != nullptr &&
        imu_splitter != nullptr &&
        imu_splitter->orientation() == Qt::Horizontal &&
        imu_splitter->count() == 2 &&
        imu_acceleration_plot != nullptr &&
        imu_gyroscope_plot != nullptr &&
        imu_acceleration_title != nullptr &&
        imu_acceleration_legend != nullptr &&
        imu_gyroscope_title != nullptr &&
        imu_gyroscope_legend != nullptr;
    bool imu_zoom_ok = false;
    if (imu_layout_ok) {
      imu_page->setEnabled(true);
      main_tabs->setCurrentWidget(imu_page);
      app.processEvents();
      const QList<int> imu_sizes = imu_splitter->sizes();
      const bool acceleration_header_inline =
          std::abs(imu_acceleration_title->geometry().center().y() -
                   imu_acceleration_legend->geometry().center().y()) <= 2;
      const bool gyroscope_header_inline =
          std::abs(imu_gyroscope_title->geometry().center().y() -
                   imu_gyroscope_legend->geometry().center().y()) <= 2;
      imu_layout_ok = imu_sizes.size() == 2 && imu_sizes[0] > 0 &&
                      imu_sizes[1] > 0 &&
                      std::abs(imu_sizes[0] - imu_sizes[1]) <= 24 &&
                      acceleration_header_inline &&
                      gyroscope_header_inline;
      {
        const double initial_span = imu_acceleration_plot->xRange().span();
        const QPointF local_position(
            imu_acceleration_plot->width() * 0.5,
            imu_acceleration_plot->height() * 0.5);
        const QPointF global_position =
            imu_acceleration_plot->mapToGlobal(local_position.toPoint());
        QWheelEvent zoom_event(
            local_position, global_position, QPoint(), QPoint(0, 120),
            Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(imu_acceleration_plot,
                                &zoom_event);
        const double zoomed_span = imu_acceleration_plot->xRange().span();
        QMouseEvent reset_event(
            QEvent::MouseButtonDblClick, local_position, global_position,
            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(imu_acceleration_plot,
                                &reset_event);
        const double reset_span = imu_acceleration_plot->xRange().span();
        imu_zoom_ok = zoomed_span < initial_span &&
                      std::abs(reset_span - initial_span) < 0.001;
        imu_layout_ok = imu_layout_ok && imu_zoom_ok;
      }
    }
    bool lidar_layout_ok =
        main_tabs != nullptr && lidar_page != nullptr &&
        lidar_splitter != nullptr && lidar_sidebar != nullptr &&
        lidar_cloud != nullptr &&
        lidar_splitter->orientation() == Qt::Horizontal &&
        lidar_splitter->count() == 2 &&
        lidar_splitter->indexOf(lidar_sidebar) == 0 &&
        lidar_splitter->indexOf(lidar_cloud) == 1;
    if (lidar_layout_ok) {
      main_tabs->setCurrentWidget(lidar_page);
      app.processEvents();
      const QList<int> lidar_sizes = lidar_splitter->sizes();
      lidar_layout_ok = lidar_sizes.size() == 2 &&
                        lidar_sizes[0] >= 300 &&
                        lidar_sizes[0] <= 440 &&
                        lidar_sizes[1] > lidar_sizes[0] &&
                        lidar_cloud->height() >= lidar_sidebar->height() - 2;
    }
    // Every LiDAR tool page owns a scroll viewport. Inactive network/power
    // controls must not increase the height or width of the point-cloud page.
    auto* lidar_tools = window.findChild<QTabWidget*>("lidarControlTabs");
    const int sensor_screenshot_arg = command_line.indexOf(
        QStringLiteral("--sensor-layout-screenshot"));
    const auto sensor_snapshot = [&](QWidget* page, const QString& suffix) {
      return sensor_screenshot_arg < 0 ||
          sensor_screenshot_arg + 1 >= command_line.size() ||
          page->grab().save(command_line[sensor_screenshot_arg + 1] +
                            suffix + QStringLiteral(".png"));
    };
    lidar_layout_ok = lidar_layout_ok && lidar_tools && lidar_tools->count() == 3;
    if (lidar_layout_ok) {
      const QStringList names = {"lidarViewScroll", "lidarNetworkScroll",
                                 "lidarPowerScroll"};
      for (int i = 0; i < names.size(); ++i) {
        lidar_tools->setCurrentIndex(i);
        app.processEvents();
        auto* scroll = qobject_cast<QScrollArea*>(lidar_tools->widget(i));
        lidar_layout_ok = lidar_layout_ok && scroll &&
            scroll->objectName() == names[i] && scroll->widgetResizable() &&
            lidar_sidebar->rect().contains(lidar_tools->geometry()) &&
            scroll->widget()->width() <= scroll->viewport()->width() &&
            sensor_snapshot(lidar_page, QStringLiteral("-lidar-%1").arg(i));
        if (lidar_layout_ok && names[i] == QStringLiteral("lidarNetworkScroll")) {
          auto* search = scroll->findChild<QPushButton*>(QStringLiteral("lidarDiscover"));
          // Layout tests start disconnected, with no confirmed Agent.
          lidar_layout_ok = search && search->isHidden() && !search->isEnabled();
        }
      }
      lidar_tools->setCurrentIndex(0);
    }
    auto* rtk_pages = window.findChild<QTabWidget*>("gnssRtkTabs");
    auto* rtk_plots = window.findChild<QWidget*>("rtkVisualization");
    bool rtk_layout_ok = rtk_pages && rtk_plots &&
        rtk_pages->count() == 3 &&
        rtk_pages->widget(2)->isAncestorOf(rtk_plots) &&
        main_tabs->indexOf(rtk_plots) == -1;
    if (rtk_layout_ok) {
      QWidget* rtk_page = nullptr;
      for (int i = 0; i < main_tabs->count(); ++i)
        if (main_tabs->widget(i)->isAncestorOf(rtk_pages))
          rtk_page = main_tabs->widget(i);
      rtk_layout_ok = rtk_page != nullptr;
      if (rtk_page) {
        rtk_page->setEnabled(true);
        main_tabs->setCurrentWidget(rtk_page);
        for (int i = 0; i < rtk_pages->count(); ++i) {
          rtk_pages->setCurrentIndex(i);
          app.processEvents();
          rtk_layout_ok = rtk_layout_ok &&
              rtk_pages->width() >= rtk_page->width() - 64 &&
              sensor_snapshot(rtk_page, QStringLiteral("-rtk-%1").arg(i));
        }
        rtk_layout_ok = rtk_layout_ok && rtk_plots->isVisible() &&
            rtk_plots->width() >= rtk_page->width() - 80;
        auto* plot_scroll = qobject_cast<QScrollArea*>(rtk_pages->widget(2));
        rtk_layout_ok = rtk_layout_ok && plot_scroll &&
            plot_scroll->widget() == rtk_plots &&
            rtk_plots->height() >= rtk_plots->minimumSizeHint().height();
        rtk_pages->setCurrentIndex(0);
      }
    }
    bool dataset_frame_layout_ok =
        main_tabs != nullptr && dataset_page != nullptr &&
        dataset_frame_label != nullptr && dataset_frame_slider != nullptr;
    bool dataset_overview_ok =
        main_tabs != nullptr && dataset_page != nullptr &&
        dataset_sensor_tabs != nullptr && dataset_camera_preview != nullptr &&
        dataset_imu_preview != nullptr && dataset_lidar_preview != nullptr &&
        dataset_sensor_tabs->count() == 4 &&
        dataset_sensor_tabs->widget(3)->objectName() == QStringLiteral("datasetGnssTabScroll") &&
        dataset_sensor_tabs->widget(0)->objectName() ==
            QStringLiteral("datasetCameraTabScroll") &&
        dataset_sensor_tabs->widget(1)->objectName() ==
            QStringLiteral("datasetImuTabScroll") &&
        dataset_sensor_tabs->widget(2)->objectName() ==
            QStringLiteral("datasetLidarTabScroll") &&
        dataset_sensor_tabs->widget(0)->isAncestorOf(dataset_camera_preview) &&
        dataset_sensor_tabs->widget(1)->isAncestorOf(dataset_imu_preview) &&
        dataset_sensor_tabs->widget(2)->isAncestorOf(dataset_lidar_preview) &&
        !dataset_sensor_tabs->isAncestorOf(dataset_playback_button) &&
        !dataset_sensor_tabs->isAncestorOf(dataset_metadata_toggle);
    if (dataset_overview_ok) {
      main_tabs->setCurrentWidget(dataset_page);
      app.processEvents();
      const int slider_width_before = dataset_frame_slider->width();
      const QString frame_text_before = dataset_frame_label->text();
      dataset_frame_label->setText(QStringLiteral(
          "Frame 999999/999999 | 2099-12-31 23:59:59.999 UTC | "
          "exposure [50, 10000, 500000, 995000] us"));
      app.processEvents();
      dataset_frame_layout_ok =
          dataset_frame_layout_ok && slider_width_before > 0 &&
          dataset_frame_slider->width() == slider_width_before;
      dataset_frame_label->setText(frame_text_before);
      app.processEvents();
      const int screenshot_arg = command_line.indexOf(
          QStringLiteral("--dataset-tab-screenshots"));
      const std::array<QWidget*, 3> previews = {
          dataset_camera_preview, dataset_imu_preview, dataset_lidar_preview};
      const std::array<const char*, 3> screenshot_names = {"camera", "imu", "lidar"};
      for (int selected = 0; selected < 3; ++selected) {
        dataset_sensor_tabs->setCurrentIndex(selected);
        app.processEvents();
        QApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        app.processEvents();
        for (int tab = 0; tab < 3; ++tab) {
          dataset_overview_ok = dataset_overview_ok &&
              previews[tab]->isVisible() == (tab == selected);
        }
        const auto* preview = previews[selected];
        auto* scroll = qobject_cast<QScrollArea*>(
            dataset_sensor_tabs->widget(selected));
        dataset_overview_ok = dataset_overview_ok && scroll != nullptr &&
            scroll->widgetResizable() &&
            scroll->widget()->height() >= scroll->widget()->minimumSizeHint().height();
        if (scroll != nullptr) {
          auto* bar = scroll->verticalScrollBar();
          bar->setValue(bar->maximum());
          app.processEvents();
          const int bottom = preview->mapTo(
              scroll->viewport(), QPoint(0, preview->height() - 1)).y();
          dataset_overview_ok = dataset_overview_ok && bottom >= 0 &&
              bottom < scroll->viewport()->height();
          bar->setValue(0);
          app.processEvents();
        }
        std::cout << "dataset_tab_layout index=" << selected
                  << " view=" << preview->width() << 'x' << preview->height()
                  << " tabs=" << dataset_sensor_tabs->width() << 'x'
                  << dataset_sensor_tabs->height()
                  << " visible=" << previews[0]->isVisible()
                  << previews[1]->isVisible() << previews[2]->isVisible()
                  << " controls=" << dataset_playback_button->isVisible()
                  << (dataset_playback_speed == nullptr)
                  << dataset_playback_position->isVisible()
                  << dataset_metadata_toggle->isVisible() << '\n';
        dataset_overview_ok = dataset_overview_ok &&
            preview->width() >= dataset_sensor_tabs->width() * 0.85 &&
            preview->height() >= dataset_sensor_tabs->height() * 0.55 &&
            dataset_playback_button->isVisible() &&
            dataset_playback_speed == nullptr &&
            dataset_playback_position->isVisible() &&
            dataset_metadata_toggle->isVisible();
        if (screenshot_arg >= 0 && screenshot_arg + 1 < command_line.size()) {
          dataset_overview_ok = dataset_page->grab().save(
              command_line[screenshot_arg + 1] + QLatin1Char('-') +
              QString::fromLatin1(screenshot_names[selected]) +
              QStringLiteral(".png")) && dataset_overview_ok;
        }
      }
      dataset_sensor_tabs->setCurrentIndex(0);
      // Native Windows delivers deferred layout requests after a page is
      // shown; inspect the settled camera page, not its previous geometry.
      app.processEvents();
      QApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
      app.processEvents();
      const auto camera_images =
          dataset_camera_preview->findChildren<QLabel*>(
              QStringLiteral("cameraImage"));
      dataset_overview_ok = dataset_overview_ok && camera_images.size() == 4;
      for (const auto* image : camera_images) {
        const QRect bounds = image->parentWidget()->rect();
        const QRect geometry = image->geometry();
        std::cout << "dataset_camera_layout image=" << geometry.x() << ','
                  << geometry.y() << ',' << geometry.width() << ','
                  << geometry.height() << " parent=" << bounds.width()
                  << 'x' << bounds.height() << '\n';
        dataset_overview_ok = dataset_overview_ok &&
            bounds.contains(geometry);
      }
      dataset_metadata_toggle->setChecked(true);
      app.processEvents();
      dataset_overview_ok = dataset_overview_ok &&
          dataset_metadata_details->isVisible();
      dataset_metadata_toggle->setChecked(false);
      app.processEvents();
      dataset_overview_ok = dataset_overview_ok &&
          !dataset_metadata_details->isVisible();
    }
    QString imu_window_report;
    const bool imu_window_ok =
        window.runImuPlotWindowSelfTest(&imu_window_report);
    const int camera_screenshot_arg = command_line.indexOf(
        QStringLiteral("--camera-gain-screenshot"));
    const bool camera_gain_ok = window.runCameraGainSelfTest(
        camera_screenshot_arg >= 0 && camera_screenshot_arg + 1 < command_line.size()
            ? command_line[camera_screenshot_arg + 1] : QString());
    const bool success = playback_controls_ok && imu_layout_ok &&
        lidar_layout_ok && rtk_layout_ok && dataset_frame_layout_ok && dataset_overview_ok &&
        imu_window_ok && camera_gain_ok &&
        minimum.width() <= kMaximumMainWindowMinimumWidth &&
        minimum.height() <= kMaximumMainWindowMinimumHeight;
    std::cout << "main_window_layout_self_test="
              << (success ? "PASS" : "FAIL")
              << " minimum=" << minimum.width() << "x"
              << minimum.height() << " limit="
              << kMaximumMainWindowMinimumWidth << "x"
              << kMaximumMainWindowMinimumHeight
              << " playback_controls="
              << (playback_controls_ok ? "PASS" : "FAIL")
              << " imu_horizontal="
              << (imu_layout_ok ? "PASS" : "FAIL")
              << " imu_zoom="
              << (imu_zoom_ok ? "PASS" : "FAIL")
              << " lidar_horizontal="
              << (lidar_layout_ok ? "PASS" : "FAIL")
              << " rtk_full_width=" << (rtk_layout_ok ? "PASS" : "FAIL")
              << " dataset_tabs="
              << (dataset_overview_ok ? "PASS" : "FAIL")
              << " dataset_frame_slider="
              << (dataset_frame_layout_ok ? "PASS" : "FAIL")
              << " imu_10s_window="
              << (imu_window_ok ? "PASS" : "FAIL")
              << " camera_gain=" << (camera_gain_ok ? "PASS" : "FAIL")
              << " " << imu_window_report.toStdString() << "\n";
    window.close();
    app.processEvents();
    return success ? 0 : 12;
  }
  window.show();
  const int update_ack=command_line.indexOf(QStringLiteral("--viewer-update-ack"));
  if(update_ack>=0&&update_ack+1<command_line.size()){
    const auto path=command_line[update_ack+1];
    QTimer::singleShot(2000,&app,[path,&app]{
      if (!update::writeStartupAcknowledgement(path))
        qWarning("Cannot write Viewer update startup acknowledgement");
      else update::scheduleUpdateCleanup(&app, path);
    });
  } else update::scheduleUpdateCleanup(&app);
  return app.exec();
}

}  // namespace prism_viewer
