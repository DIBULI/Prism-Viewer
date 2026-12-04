#pragma once
#include "dataset/image_sequence_exporter.hpp"
namespace prism_viewer::dataset {
struct CommonExportResult {
  bool success = false, cancelled = false;
  std::array<uint64_t,4> images{};
  std::array<uint64_t,2> imu_samples{};
  uint64_t lidar_points = 0, lidar_files = 0, lidar_batches = 0, lidar_imu_samples = 0, gnss_observations = 0;
  std::string error;
};
// New destination outside the source; bounded streaming sensor conversion.
// No timestamp alignment, point filtering, camera processing, or source changes.
CommonExportResult exportCommonDataset(const std::filesystem::path& source,
    const std::filesystem::path& destination,
    const DatasetValidationProgressCallback& progress = {},
    const DatasetValidationCancelCallback& cancelled = {});
}
