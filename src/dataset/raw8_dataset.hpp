#pragma once
#include "dataset/dataset_browser.hpp"

namespace prism_viewer::dataset {
struct Raw8Dataset {
  std::array<std::vector<DatasetImageEntry>, 4> cameras;
  std::array<uint64_t, 4> dropped{};
  std::vector<uint64_t> timestamps;
  // Each slot is the latest actual sample, never a fabricated synchronized frame.
  // A missing/expired slot is -1. All camera timestamps, including extra tail
  // frames, appear in the union timeline.
  std::vector<std::array<int, 4>> display;
  uint64_t bytes = 0;
  uint8_t raw_format = 0; // Wire format verified against the manifest and every RAW frame.
  bool complete = false;
  bool mixed = false; // 21312: JPEG cam0/3 and RAW8 cam1/2.
  // Missing or mixed clock semantics cannot form a common time axis. Retain
  // every image for ordinal/manual browsing instead of inventing timestamps.
  bool ordinal_only = false;
};
Raw8Dataset loadRaw8Dataset(const std::filesystem::path& root,
                             const DatasetValidationCancelCallback& cancelled = {});
QImage loadRaw8DatasetImage(const DatasetImageEntry& entry);
QImage loadProfileDatasetImage(const DatasetImageEntry& entry);
DatasetValidationResult validateRaw8Dataset(
    const std::filesystem::path& root,
    const DatasetValidationProgressCallback& progress,
    const DatasetValidationCancelCallback& cancelled);
// Recorder-only finalization gate. Playback still requires complete=1.
DatasetValidationResult verifyUnpublishedRaw8Dataset(const std::filesystem::path& root);
}  // namespace prism_viewer::dataset
