# Firmware upgrade compatibility — 1.4.1

The release pins SDK `eb7e1269b3976d3f2ed1e6a8b4ea5a97a5ce2c44`.
Its four Host distributions and ARM64 RK-local library were built from one
source revision and passed their platform test suites before publication.

- The actual 413GSV0, 415RSV0 and 21312V0 Agent 1.4.1 / Board 0.5.4 full-r0
  ZIPs passed package inspection in English and Chinese paths. Twelve loopback
  upgrade transactions checked their actual Agent, BOOT and full-archive bytes
  against simulated 1.3.0, 1.3.1, 1.4.0 and 1.4.1 devices.
- The unchanged 415RSV0 Agent 1.3.1 / Board 0.5.3 full-r1 ZIP also passed a
  simulated 1.3.0-to-1.3.1 upgrade using SDK 1.4.1. The core regression suite
  additionally covers rejected setup, rollback, Loader failure and stale results.
- Public SDK examples built and passed 19 tests on macOS. Local Viewer testing
  against the exact published macOS runtime passed 91 of 92 tests, including
  playback, export, SDK loading and updater cleanup. The remaining test aborted
  during Apple AddressSanitizer initialization, reproducing the pre-existing
  host limitation documented in [common export validation](common-export-validation.md).
  Release CI runs the complete platform suites independently.

These checks use synthetic peers and recorded fixtures. They do not claim a
new physical-device firmware installation or camera qualification.
