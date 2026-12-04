# Common export validation — 2026-12-04

Viewer 1.4.1, local macOS arm64 build; pinned SDK remains 1.4.0. No device,
firmware, published tag, release asset or website was changed by this work.

- Image fixtures: 413 JPEG bytes unchanged; 415 native 5120×3072 and 21312
  native 4096×3072 RAW8 PNG pixels verified. Mixed 21312 JPEG/PNG metadata and
  independent camera counts preserved.
- Sensor conversion: exact decimal timestamps, SI IMU values, duplicate and
  regressed sample ordering, 64-bit receiver timestamps, Livox line fields,
  XT32 signed point offsets, and missing time flags checked independently of
  the writer. Binary PCD fields and byte sizes decoded by the test.
- RTK/GNSS: receiver CSV and original sentences preserved, including quoted
  commas/newlines and recorded invalid-checksum flags; raw correction files
  and IMU synchronization/sample metadata retained.
- Source protection: existing destination, nested destination, path escape,
  symlinks, truncated ranges, non-finite values, invalid/overflowing timestamps,
  active manifests and concurrent input changes rejected. Cancellation and
  failed exports leave no published output/staging directory.
- UI: Chinese/space paths, export menu, IMU-only 100,000-sample dataset,
  background event-loop responsiveness and close-to-cancel passed. Existing
  three-model image-export UI passed.
- End-to-end: the real Viewer recorder's generated full fixture exported all
  four cameras, both onboard IMUs, LiDAR points, LiDAR IMU, GNSS and correction
  data. A separate Python standard-library reader compared output with source
  containers and indexes; all checks passed. These are synthetic recorded
  fixtures, not new hardware measurements.
- Regression: 91 of 92 local tests passed after correcting test environment
  access for local-loopback NTRIP and offscreen Qt. The remaining, unchanged
  `bounded-audit-sanitized` test aborts in Apple AddressSanitizer initialization
  (`sanitizer_malloc_mac.inc:189`). An independent empty `int main(){return 0;}`
  binary with the same sanitizer flags reproduces the startup failure. This
  environment limitation is not reported as a passing sanitizer check.
- The final IMU-metadata preservation and strict timestamp cases also passed
  the targeted common-export/backend and UI rerun.

Windows/Linux binaries and release publication are not part of this local
validation. The release workflow has been prepared for Viewer 1.4.1 while
retaining the existing SDK pin and prior playback/upgrade fixes.
