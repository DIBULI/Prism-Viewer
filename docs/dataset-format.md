# Prism Viewer 数据集格式

## Exporting all-received v6 recordings

ROS1 and ROS2 export accepts completed v6 recordings with
`recording_stream_policy=all-received`,
`timestamp_policy=source-preserved-see-per-stream-flags`, and
`alignment=not-asserted`. Empty optional streams and unequal camera counts do
not prevent exporting the recorded samples. Source timestamps, including zero
or clock regressions, are preserved without inventing UTC or alignment.
The exported `/prism/recording_info` string topic records that synchronization
is not guaranteed; per-sample source flags remain in the original dataset.
Unknown time-domain declarations and invalid payloads are still rejected.
Legacy synchronized v6 recordings retain their stricter time checks.

## Device model metadata

New datasets use a UTF-8 `key=value` text manifest named `dataset.info`.
Web recording also stores its status counters in this file (`web.*` fields),
and no longer produces a separate JSON manifest. Existing JSON sidecars remain
read-only compatible for old Web downloads; they are not rewritten or removed.
`device_model=413GSV0` identifies four-1.3-MP global-shutter recordings;
`device_model=415RSV0` identifies Prism-415RSV0 recordings. Historical `A4L` and
`Prism-A4L` values normalize to **413GSV0**, as do missing or empty model fields.
Readers also accept `Prism-413GSV0`; existing datasets are never rewritten.
Viewer displays the model in the dataset summary, metadata and validation report.
Unknown explicitly named models are preserved, not silently relabeled as A4L.
Existing files are never rewritten when opened. Early experimental JSON manifests
remain readable; new recordings use text.

## 413GSV0-Mono

With Agent 1.4.2 a four-camera monochrome device declares
`device_model=413GSV0-Mono`. Viewer preserves this name in its v6 JPEG
recording and export manifests. The four 1280 × 1024 streams use the 413
index layout and microsecond exposure fields. Original image export copies
JPEG bytes, and PNG export writes single-channel Gray8 at the source resolution.
An absent model is never interpreted as Mono based on image color or size.

## Prism-415RSV0 RAW8 playback

RAW8 and 21312V0 mixed JPEG/RAW8 recordings also load companion `imu0.tum`,
`imu1.tum`, `lidar.tum` (with its point containers) and `lidar_imu.tum` from the
dataset directory. The local IMU and LiDAR tabs show the recorded samples, and
playback includes sensor samples beyond the last camera frame. Missing streams
are shown as absent; malformed sensor indexes produce an explicit open error.
Opening and playback do not modify the dataset.

When camera timing is unknown, images remain available for ordinal browsing
while IMU and LiDAR play on their recorded timestamps. Moving between those
images does not seek the sensor timeline or imply image/sensor synchronization.

Open a completed recording directory using **Datasets → Open**. It contains
`dataset.info` and `camera0` through `camera3`, each with a `.jsonl` index and a
`.pr8-stream` lossless RAW8 container. Both the current text manifest
(`format=prism-raw8-dataset-v1`) and early schema-1 JSON manifest are readable.
The 415RSV0 manifest uses `codec=raw8-b8g2-lossless` for B8G2 frames or
`codec=raw8-rice-lossless` for older PRG8 frames. One codec applies to all
four streams. A mismatch between the manifest and any frame stops playback
or export. Opening a recording leaves its files intact. Wait for saving
to finish before starting playback.

Four images can be played, paused, sought by time step, and enlarged separately.
The timeline is the union of camera sample timestamps: unequal frame counts and
extra tail frames are retained. Each tile shows the latest actual sample; the
time-step label and image tooltip identify its frame number and age. A camera
without a current sample is left empty. These independent diagnostic timestamps
are **not synchronized exposure UTC**; a time step does not claim simultaneous
four-camera exposure.

RAW8 is decoded to native 8-bit Bayer grayscale. Scaled previews average each
2×2 Bayer cell and apply the existing sRGB display transfer, without automatic
brightness changes. Original pixels and source files remain unchanged.
Full-resolution decoding runs in a bounded background worker. Seeking replaces
only pending display work, never recorded data. Playback speed can be limited by
the computer's decoding throughput.

Opening checks manifest fields, indexes, frame headers, byte ranges, counts and
source continuity. Decoding follows the recorded container version; historical
containers with payload CRCs keep their existing integrity checks.
**Validate dataset** rereads and decodes every frame, with cancellation/progress.
Truncation, corruption, unaccounted gaps and counter mismatches are errors.
Accounted disk queue drops are warnings with per-camera counts; finalized does
not mean gap-free recording. Diagnostic timing is also reported as a warning.
The 415RSV0 writer evicts the oldest pending whole image at the 12-frame/192-MiB
limit, never a writer-owned frame. Gap counts transfer to the next retained
same-camera index entry or its trailing-drop count. `cameraN_dropped` and
`dropped_frames_total` persist per-camera and total discarded images;
`queue_policy=drop_oldest_queued` identifies this policy. An oversized incoming
frame is rejected without evicting otherwise useful queued data.

Playback does not require a GPU or connected device. GPU-required capture and
compression behavior is unchanged. ROS bag export is not provided for this RAW8
format; the A4L playback/export path is unchanged.

## 21312V0 mixed-camera playback

Completed `prism-mixed-dataset-v1` recordings open in the same four-camera
preview and timeline. Cam0/3 display their original 1280×1024 JPEG images;
cam1/2 display 4096×3072 (12M) RAW8 grayscale. Play/pause, playback speed,
timeline seeking, frame jumps and individual image enlargement are supported.

The timeline retains every actual timestamp from all cameras. Each camera uses
its own recorded output rate to determine whether its last image is still
current; a missing/expired image is blank rather than silently held forever.
Frame IDs, trigger sequence, exposure and gain remain tied to each source image.
Unknown or mixed clock semantics allow manual ordinal browsing only, without
inventing synchronization or UTC. Empty camera lanes and accounted recording
drops are retained. Original zero exposure/gain metadata is not repaired by the
reader.

This path previews and validates camera streams. Companion IMU/GNSS/LiDAR files
remain in the dataset; this camera reader does not validate or play those streams.
The existing 413GSV0 multi-sensor playback path is unchanged. Image-sequence
export remains available for all three models; ROS bag export of mixed/profile
recordings is not implemented.

Viewer 顶部的“录制...”菜单提供“完整数据集”和“仅录制 IMU”两种模式。
两种模式都只允许在确认 **USB 3.0 或更高速度** 连接时启动。USB 2.0、
断开、速度未知或状态超过 10 秒未更新时禁止录制；选择目录和确认覆盖后，
会在创建/替换文件前重新读取实际链路速度。录制中失去 USB 3.x 确认时会
结束当前录制、按既有完整性检查保存已接收的数据并提示，不会主动停止采集。
恢复连接后需手动开始新录制。此限制不影响离线回放或 RK 本地 Web 录制。
`imu0` 和 `imu1` 始终表示 sensor-board 上的两路板载 IMU；选择
Mid-360/Mid-360S 后，还可以把雷达内置 IMU 单独记录为 `lidar_imu.tum`。

## 结构概览

### GNSS / RTK recording

Viewer and Web record the same `receiver-observations-v1` sidecar format.
Recording is implemented by the applications; the SDK provides data reception,
device control and downloads of existing datasets, not a dataset recorder API.
Both Viewer recording modes include available GNSS data without starting RTK/CORS.

| Files | Contents |
|---|---|
| `gnss_observations.bin` / `.csv` | Original GGA/RMC/GSA/GSV/GST/ADRNAVA sentences, including checksums, with sequence, session, byte offset/size and receive-time index. No line endings are added. |
| `gnss_receiver.csv` | GGA solution type and validity, satellites used, HDOP, position, ellipsoidal height and available correction age. |
| `gnss_receiver_rtk.csv` | Independent receiver RTK solution/status, validity, satellites used, coordinates and available N/E/U standard deviations. |
| `gnss_quality.csv` | GSA DOP and GST precision with original epochs; precision is not attached to a different solution epoch. |
| `gnss_status.csv` | New/no-new data, cache gaps, session changes and query failures. |

Missing fixes are retained as invalid records with empty coordinates. No new
receiver solution means no new position row; the last position is never repeated
as a new measurement. Missing precision is empty, not zero. GNSS loss does not
stop other sensor acquisition. File I/O failures still report recording errors.
The manifest includes separate counts for observations, GGA, RTK, quality, cache
gaps and query errors; dataset completion does not guarantee gap-free GNSS.

`recording_elapsed_us` is the batch read time relative to recording start, **not**
measurement UTC. `agent_received_monotonic_ms` is the device receive clock, and
`agent_session` distinguishes restarts. GGA/GST epochs are UTC time-of-day; the
date remains in the raw RMC. RTK epochs use GPS week/milliseconds. Do not equate
these clocks to camera/IMU measurement timestamps or Unix UTC. Viewer excludes
pre-recording cache history conservatively using record ages and host elapsed
time; the first query/transport boundary may omit a few start-edge samples.

These ASCII messages are not full-frequency binary observations, ephemerides
or a complete CORS correction stream. Existing rover/base RTCM files contain
only bytes actually delivered through their respective interfaces.

Viewer 1.4.0 adds a local **RTK / GNSS** playback tab for 413GSV0, 415RSV0 and
21312V0 recordings containing `gnss_observations.csv` and `.bin`. It replays the
original checksummed GGA/ADRNAV reports, solution states, satellite reports and
receiver-estimated precision; it does not solve positions from RTCM. Missing
GNSS remains missing. Checksum failures and cache gaps do not become fixes.
Playback keeps the original receiver epochs and separates trajectory segments
at recorded discontinuities. Seeking backwards rebuilds only the prefix up to
the selected time. Pausing freezes the recorded state, including freshness.

When synchronized IMU arrival anchors cover every observation within two
seconds, playback uses approximate reception time mapped to the sensor timeline,
as the existing GNSS bag exporter does. This is **not measurement UTC**. Otherwise
the RTK tab uses its own recording-relative clock: selecting it makes Play/Pause
and its position slider control GNSS independently of images/IMU/LiDAR. RAW
`host_elapsed_us` is not assumed to share the companion recorder's time origin.
The UI identifies which time policy is in use. Original dataset files are never
modified. Separate receiver summary CSVs alone are not used to synthesize raw
reports or satellite observations.

### Receiver binary observations, ephemerides and CORS

Updated Web and Viewer record the additional `receiver-cors-bytes-v1` stream:

| Files | Contents |
|---|---|
| `gnss_raw.bin` / `.csv` | Original mixed receiver bytes, including enabled binary observations and ephemerides; receive-time, session, global sequence, byte offset/size, flags and known loss count |
| `cors_rtcm.bin` / `.csv` | Module-received CRC-accepted CORS RTCM3 fragments and the same index fields |
| `gnss_raw_status.csv` | Cache/session gaps, source gaps, empty queries and query failures |

This stream is separate from the filtered ASCII observation files above.
Bytes are not decoded, resampled or re-encoded. Index rows are fragments, not
complete messages. A GNSS gap/session change invalidates partial-frame decoding;
never concatenate across a gap as though the stream were continuous.
`lost_bytes=0` on a gap means the loss amount is unknown. CORS bytes exclude
HTTP headers, account credentials and corrupt RTCM rejected by the module.
They do not prove a frame was successfully applied by the receiver.

The manifest separately reports `gnss_raw_bytes`, `cors_rtcm_bytes`,
`gnss_raw_gap_events` and `gnss_raw_query_errors`. An empty file means no bytes
were recorded, not that observations/ephemerides can be reconstructed. A
matching updated SDK/device application is required. Original measurement
epochs remain in the receiver messages; receive-time indexes are not UTC.
Record long enough to cover the configured ephemeris period (currently 120 s).
First/last polling boundaries and transport latency are not claimed to be exact
sensor-epoch recording boundaries. Recording never starts RTK/CORS implicitly.

一个 Prism 数据集是一个必须整体保存和移动的目录，内部文件分为四层：

```text
dataset.info                         录制清单、格式版本、完成状态和计数

cam0.tum ─┐
cam1.tum ─┼──> camera-data-0000.bin 相机索引按偏移和长度引用 JPEG 容器
cam2.tum ─┤        ...
cam3.tum ─┘

lidar.tum ───> lidar-data-0000.bin   点云索引按偏移和长度引用点数据容器

imu0.tum                            直接保存板载 IMU0 的 SI 数据
imu1.tum                            直接保存板载 IMU1 的 SI 数据
lidar_imu.tum                       直接保存可选的雷达内置 IMU SI 数据
rover_rtcm.bin                      GNSS 接收机上行的原始 RTCM3 字节流
rover_rtcm.csv                      rover 原始流的接收时间与字节范围索引
base_rtcm.bin                       CORS 下发并成功送入 Agent 的原始 RTCM 字节流
base_rtcm.csv                       base 原始流的接收时间与字节范围索引
time_sync.csv                       RK/SensorBoard 时间同步状态快照
```

| 文件 | 作用 | 是否直接包含传感器数据 |
|---|---|---|
| `dataset.info` | 描述版本、录制模式、时间域、存储格式、样本计数和丢弃计数 | 否 |
| `cam0.tum`…`cam3.tum` | 四路相机索引；每行定位一个 JPEG，并保存实际曝光时间 | 否 |
| `camera-data-NNNN.bin` | 多个相机 JPEG 顺序拼接而成的二进制容器 | 是 |
| `imu0.tum`、`imu1.tum` | 两路板载 IMU 的时间戳、加速度和角速度 | 是 |
| `lidar.tum` | LiDAR 点云批次索引及原始时间来源信息 | 否 |
| `lidar-data-NNNN.bin` | 多个笛卡尔点云批次顺序拼接而成的二进制容器 | 是 |
| `lidar_imu.tum` | Mid-360/Mid-360S 内置 IMU 及其时间来源信息 | 是 |
| `rover_rtcm.bin` | 从设备 GNSS 流中提取并经 CRC 校验的完整 RTCM3 帧；不包含 NMEA | 是 |
| `rover_rtcm.csv` | rover 原始 RTCM 的接收顺序、时间、偏移、长度和 Agent 丢弃计数 | 否 |
| `base_rtcm.bin` | CORS 收到且已经成功送入 Agent 的原始 RTCM2.x/RTCM3.x 字节 | 是 |
| `base_rtcm.csv` | base 原始 RTCM 的接收顺序、时间、偏移和长度 | 否 |
| `time_sync.csv` | 录制期间的 GPS/RK-PTP/未同步状态历史 | 是 |

索引中的 `container_path` 是相对于数据集根目录的容器文件名，例如
`camera-data-0000.bin`。`byte_offset` 从容器文件开头以字节计数，
`byte_size` 是该记录占用的字节数。因此不能只复制 `.tum` 文件，也不能单独重命名
容器文件；应始终移动或归档整个数据集目录。以 `#` 开头的 `.tum` 行是注释，
其余行的第一列都是十进制秒时间戳，精度为 1 微秒。

## 当前完整布局（v6）

下面是“完整数据集”并启用 LiDAR 时可能出现的最大文件集合：

```text
dataset/
├── dataset.info
├── imu0.tum
├── imu1.tum
├── lidar_imu.tum          # 可选：Mid-360/Mid-360S 内置 IMU
├── rover_rtcm.bin
├── rover_rtcm.csv
├── base_rtcm.bin
├── base_rtcm.csv
├── time_sync.csv
├── cam0.tum
├── cam1.tum
├── cam2.tum
├── cam3.tum
├── lidar.tum              # 可选：LiDAR 点云索引
├── camera-data-0000.bin
├── camera-data-0001.bin   # 数据接近 1 GiB 时自动创建
└── lidar-data-0000.bin    # 仅完整模式并启用 LiDAR 时包含点数据
```

新录制的容器接近 1 GiB 后会按编号创建下一个文件，例如
`camera-data-0001.bin`、`lidar-data-0001.bin`。编号只表示容器分卷顺序，
不表示相机编号或 LiDAR 设备编号。

四种录制组合的实际目录结构如下：

### 完整数据集，不启用 LiDAR

```text
dataset/
├── dataset.info
├── imu0.tum
├── imu1.tum
├── rover_rtcm.bin
├── rover_rtcm.csv
├── base_rtcm.bin
├── base_rtcm.csv
├── time_sync.csv
├── cam0.tum
├── cam1.tum
├── cam2.tum
├── cam3.tum
└── camera-data-0000.bin
```

### 完整数据集，启用 LiDAR

```text
dataset/
├── dataset.info
├── imu0.tum
├── imu1.tum
├── lidar_imu.tum
├── rover_rtcm.bin
├── rover_rtcm.csv
├── base_rtcm.bin
├── base_rtcm.csv
├── time_sync.csv
├── cam0.tum
├── cam1.tum
├── cam2.tum
├── cam3.tum
├── lidar.tum
├── camera-data-0000.bin
└── lidar-data-0000.bin
```

### 仅录制 IMU，不启用 LiDAR

```text
dataset/
├── dataset.info
├── imu0.tum
├── imu1.tum
├── rover_rtcm.bin
├── rover_rtcm.csv
├── base_rtcm.bin
├── base_rtcm.csv
└── time_sync.csv
```

### 仅录制 IMU，启用 LiDAR

```text
dataset/
├── dataset.info
├── imu0.tum
├── imu1.tum
├── lidar_imu.tum
├── rover_rtcm.bin
├── rover_rtcm.csv
├── base_rtcm.bin
├── base_rtcm.csv
└── time_sync.csv
```

不同录制选项对应的内容如下：

| 录制模式 | 未选择 LiDAR | 选择 LiDAR |
|---|---|---|
| 完整数据集 | 四路相机 + 两路板载 IMU + 双路原始 RTCM | 四路相机 + 两路板载 IMU + 点云 + 雷达内置 IMU + 双路原始 RTCM |
| 仅录制 IMU | 两路板载 IMU + 双路原始 RTCM | 两路板载 IMU + 雷达内置 IMU + 双路原始 RTCM；不录制相机和点云 |

## `dataset.info` 清单

`dataset.info` 是逐行 `key=value` 的 UTF-8 文本文件。下面是完整模式并启用
LiDAR 时的简化示例；实际文件还会包含每路计数和丢弃统计：

```ini
format=prism-dataset-v6
complete=1
recording_mode=full
image_storage=chunk-v1
camera_index=chunk-v2-with-actual-exposure
lidar_storage=cartesian-mm-chunk-v2-with-time-source
lidar_imu_storage=tum-si-v2-with-time-source
rover_rtcm_storage=raw-rtcm3-v1
rover_rtcm_index=csv-v1
base_rtcm_storage=raw-rtcm-v1
base_rtcm_index=csv-v1
time_sync_storage=csv-v1
time_domain=rk-clock-realtime
timestamp_epoch=unix
timestamp_resolution_us=1
camera_timestamp_reference=trig0-rising-edge
lidar_timestamp_reference=batch-base
point_deskew=none
```

录制开始时先原子写入 `complete=0`；只有停止录制、关闭文件并确认必需数据流
非空后，才会替换为 `complete=1`。因此消费程序应先检查 `format`、
`recording_mode` 和 `complete`，再依据各个 `*_storage` 字段决定哪些可选文件
必须存在。不要仅凭目录中是否碰巧残留某个文件来判断数据集类型。

相机 JPEG 不再分别创建小文件，而是按完整四相机帧集顺序追加到不超过
1 GiB 的容器中（旧版的 8 GiB 容器仍可读取）。这样可以避免 exFAT 大分配单元导致的空间和写放大，也会显著
减少目录元数据更新。Viewer 仍可读取和导出旧的 v3/v4/v5 数据集；这些版本
没有 `lidar_imu.tum` 时按“未录制雷达 IMU”处理。

v6 的所有数据第一列统一采用录制开始时选定的公共传感器微秒时间轴。

实际录制会在开始时锁定以下两种时间域之一：

- Sensor Board 尚未锁定外部 PPS/NMEA 时，使用
  `time_domain=sensor-board-clock`、`timestamp_epoch=boot`。时间从 Sensor
  Board 启动时的 0 开始，所有传感器仍处于同一内部时间轴。
- 外部时间已经锁定时，使用
  `time_domain=rk-clock-realtime`、`timestamp_epoch=unix`，时间戳表示 UTC。

同一次录制不允许在这两种 epoch 之间切换；若外部时间在录制过程中锁定或丢失，
Viewer 会结束为失败并提示重新开始录制，避免一个数据集内出现巨大时间跳变。
这里的“对齐”只要求 Camera、板载 IMU、LiDAR 点云和雷达 IMU 使用同一设备时间域。
各传感器仍保留原生采样频率，不做重采样、曝光中心补偿或点云运动去畸变。
Viewer 主机时间只用于记录录制作业的开始/结束信息，不生成或后备任何测量戳。

## 原始 RTCM

录制器保存两路彼此独立、可直接重新送入解码器的二进制流：

- `rover_rtcm.bin` 是 Sensor Board 所接 GNSS 接收机的上行数据。Agent 从混合的
  NMEA/RTCM 输入中只提取具有正确 RTCM3 帧长和 CRC24Q 的完整帧，因此该文件
  不包含 NMEA，也不包含损坏或不完整帧。
- `base_rtcm.bin` 是 Viewer 从 CORS/NTRIP 收到并已成功通过 SDK 送入 Agent 的
  原始字节，保持服务端 RTCM2.x 或 RTCM3.x 格式，不做重编码、拆帧或合并。

二进制文件只按接收顺序拼接原始字节。对应 CSV 用于按录制时序重放：

```text
# rover_rtcm.csv
batch_index,recording_elapsed_us,host_receive_unix_us,byte_offset,byte_size,stream_sequence,agent_dropped_bytes

# base_rtcm.csv
batch_index,recording_elapsed_us,host_receive_unix_us,byte_offset,byte_size
```

`recording_elapsed_us` 来自 Viewer 单调时钟，是回放时恢复每批输入节奏的依据；
`host_receive_unix_us` 仅用于诊断。`byte_offset`/`byte_size` 定位 `.bin` 中的原始
字节。`stream_sequence` 是 Agent 的 USB 事件序号，`agent_dropped_bytes` 是自本次
订阅开始累计的丢弃字节数。录制结束时该值非零会使数据集保持
`complete=0`，避免把缺失 rover 输入的数据集用于算法复现。

两路 RTCM 文件在没有 GNSS 或未连接 CORS 时允许为空；这表示录制期间确实没有
对应输入，不会影响 Camera、IMU 或 LiDAR 数据集本身的有效性。

旧软件 RTK raw/smoothed 结果文件 `gps_rtk.csv` 不再生成，也不再回放。
包含此旧文件或旧结果声明的数据集会明确报告不支持；不会转换或删除原文件。
原始 RTCM 字节及其时间索引仍保留。

## 时间同步状态

`time_sync.csv` 在录制开始时立即写入一条状态，此后随 Viewer 对
`DeviceInfo` 的周期刷新继续记录（正常采集约 1 Hz）。每行字段为：

```text
sample_index,recording_elapsed_us,host_receive_unix_us,rk_system_time_us,device_info_version,sensor_board_online,sensor_board_time_synced,time_sync_provider,time_sync_provider_name,imu_time_synced_mask,sensor_board_error_flags
```

`recording_elapsed_us` 使用 Viewer 单调时钟，因此即使主机或 RK 系统时间发生
校时跳变，也能保持状态观测顺序；`host_receive_unix_us` 是 Viewer 收到状态时的
主机 UTC，`rk_system_time_us` 是最近一个 RK heartbeat 报告的当前设备时间，
尚未收到 heartbeat 时允许为 0。在 `boot` epoch 下它是启动相对时间，在
`unix` epoch 下它是 UTC。`time_sync_provider` 的值为 `0`（Sensor Board 内部
启动时间）、`1`（Host UTC 经 Sensor Board）、`2`（外部 GPS/RTK）或 `255`
（旧版 Agent 只能确认已同步、无法报告来源）。

`sensor_board_time_synced` 表示 Sensor Board 的公共传感器时间轴是否可用；新版
固件从启动起即为 1。是否锁定外部 UTC 由 `time_sync_provider=2` 单独表示。
`imu_time_synced_mask` 的 bit0/bit1 分别表示板载 IMU0/IMU1 是否使用同步时间。
`dataset.info` 中的 `time_sync_samples` 保存快照数量，
`time_sync_provider_transitions` 保存录制期间观测到的来源切换次数。时间同步状态
是独立状态流，不会被重复写入每一行高频 IMU 或相机索引。

## 板载 IMU

`imu0.tum` 和 `imu1.tum` 分别保存两路板载 IMU，每行格式为：

```text
timestamp_s ax_m_s2 ay_m_s2 az_m_s2 gx_rad_s gy_rad_s gz_rad_s
```

时间戳保留到微秒；加速度单位为 `m/s²`，角速度单位为 `rad/s`。v6 只写入
`timestamp_synced=1` 的板载 IMU 样本，未同步样本计入 manifest 的
`unsynced_imuN_samples_dropped`。录制启动后按设备检测到的 IMU 通道等待内部
FSYNC/时间戳同步稳定：每路至少连续 200 个样本，覆盖至少 250 ms，序号连续、
无 sample-gap，间隔在 625–1875 us，且最新数据不超过 500 ms。只检测到一路时
只等待该路，另一索引保持为空；检测到两路时需要两路都稳定。此过程无需 GPS。

界面先显示“等待 IMU 同步稳定”；15 秒仍未稳定则结束录制并报错。
公共录制边界取就绪时所需各 IMU 的最新时间戳最大值，正式 IMU、相机、LiDAR
索引只接收该边界之后的数据。启动阶段的 IMU 时间戳回跳不导致录制失败，
但就绪后的回跳、重复时间戳、IMU 同步丢失或 sample-gap 会停止录制并标记
`complete=0`。不会重开启动保护来掩盖中途异常，也不会修改传感器原始时间戳。

`imu_metadata.csv` 保存原始 IMU 数值、原始时间戳、序号及同步/gap 标志，
以 `startup` / `recording` / `rejected` 区分阶段。`dataset.info` 新增
`startup_policy`、`startup_required_imu_mask`、`startup_ready`、
`recording_start_us`、`startup_elapsed_us`、`startup_imuN_samples`、
`startup_imuN_backsteps` 等诊断信息。启动丢弃不计作正式录制丢帧。
GPS/RTK、RTCM 和校时状态是独立诊断流，从按下录制开始保留，不等待 IMU。

## 雷达内置 IMU

选择 LiDAR 后，`lidar_imu.tum` 独立保存 Mid-360/Mid-360S 的内置 IMU。v6
写入的每行格式为：

```text
timestamp_s ax_m_s2 ay_m_s2 az_m_s2 gx_rad_s gy_rad_s gz_rad_s model device_type time_type sample_id timestamp_raw timestamp_synced tai_offset_applied
```

- 加速度和角速度已经转换为 SI 单位：`m/s²`、`rad/s`。
- `model` 为 `1`（Mid-360）或 `2`（Mid-360S）；`device_type` 保留 Livox
  上报的设备类型。
- `time_type` 和 `timestamp_raw` 保留雷达原始时钟域及原始纳秒值。原始 PTP
  时间可能采用 TAI，不能直接当作 Unix UTC。
- 第一列 `timestamp_s` 是从雷达测量时间归一化到 manifest 声明的公共传感器
  时间域的值。
  `timestamp_synced=1` 表示来源已同步；`tai_offset_applied=1` 表示转换时应用了
  TAI 到 UTC 的偏移。v6 不把 RK 或 Viewer 的接收时刻伪装成雷达测量时间，
  未同步样本会被丢弃并计入 `unsynced_lidar_imu_samples_dropped`。
- `sample_id` 是雷达 IMU 的独立样本序号，与板载 IMU 序号和点云批次号无关。

导入器继续接受旧数据集的七字段紧凑行和 v5 的六字段来源后缀；v6 录制器始终
写入上述完整来源信息。

## 相机

`cam0.tum` 到 `cam3.tum` 每行固定格式：

```text
timestamp_s container_path byte_offset byte_size actual_exposure_us
```

`byte_offset` 和 `byte_size` 都以字节为单位。索引只会在对应 JPEG 已完整写入
容器后提交。`actual_exposure_us` 是该相机生成这一帧时真正采用的曝光时间，
来自同一 `frame_id` 的 `VIDEO_META.exposure_us[camera]`；PL 自动曝光和手动
曝光模式下都必须位于当前运行时曝光上下限及帧率允许的曝光上限内，不能写入
默认值或 `0`。

四路相机使用同一个帧集时间戳，只采用有效视频元数据中的
`trigger_time_ns / 1000`；该字段是 Sensor Board 公共时间轴上的四路公共 TRIG0
上升沿，不包含各路曝光中心补偿。没有外部 PPS/NMEA 时它仍使用 Sensor Board
启动时间，不会退回 Agent 单调时钟或 Viewer 到达时间。Viewer 只录制四路 JPEG
完整、同帧元数据匹配、四路实际曝光有效且具有有效公共时间戳的帧集。

## LiDAR 点云

`lidar.tum` 每行固定格式：

```text
timestamp_s container_path byte_offset byte_size point_count model device_type time_type batch_id timestamp_raw time_interval_100ns timestamp_synced tai_offset_applied
```

每个点在 `lidar-data-*.bin` 中固定占 16 字节：`x_mm`、`y_mm`、`z_mm` 三个
little-endian int32，随后是 uint8 reflectivity、uint8 tag、uint8 line 和
uint8 line_flags。`line_flags` bit 0 表示线号有效，其余位必须为 0；有效
`line` 为 0–3，由 Agent 按原始 UDP 包内点序号 `% 4` 生成，合批和导出后
不重新编号。旧数据的两个零字节表示线号不可用。详见 [line 说明](livox-line.md)。
`model` 为 `1`（Mid-360）或 `2`（Mid-360S），与用户开始采集时的明确选择
一致。第一列 `timestamp_s` 是 Agent 从该批次的雷达测量时间归一化到 manifest
声明的公共传感器时间域的值；`timestamp_raw` 和 `time_type` 保留 Livox 原始
时间来源。
`time_interval_100ns` 保留雷达上报的批内时间间隔字段（单位 0.1 us），
`timestamp_synced` 和 `tai_offset_applied` 说明归一化来源。v6 只写入同步批次。
原始 PTP 可能采用 TAI，因此导出 ROS 时必须使用索引第一列 RK 时间，不能把
原始纳秒直接用作 ROS 时间。
导出 ROS Bag 时，Viewer 使用批次基准时间、`time_interval_100ns` 和点序号恢复
每点时间，并按 Livox ROS Driver 2 默认的 10 Hz（100 ms）窗口聚合为
`sensor_msgs/PointCloud2`。header stamp 是帧内第一点的 Unix epoch 纳秒时间，
每个点的 uint32 `offset_time` 字段是相对该基准的纳秒偏移；最后不足 100 ms 的
尾帧也会输出。这里只恢复时间，不对坐标做运动去畸变，所以
`point_deskew=none`。PointCloud2 同时输出 UINT8 `line`（偏移 14）和
UINT8 `line_valid`（偏移 15），每点仍为 20 字节。

## 写盘和丢帧

图像与 LiDAR 由独立写盘线程按公共传感器时间排序处理，避免阻塞 USB 接收线程。待写
图像队列最多保存 256 个完整帧集，LiDAR 队列最多保存 512 批，二者共用
128 MiB 的内存上限；图像与点云各使用 4 MiB 顺序写缓存、1 GiB 分卷。
停止录制会等待写线程排空队列并刷新文件。413GSV0 图像队列满时淘汰最老的待写完整帧集，
不动正在写入的帧，也不淘汰 IMU、GNSS 或 LiDAR 来腾空间。
超出整个队列上限的单个新帧集会被拒绝，不清空原有待写图像。
`camera_queue_dropped_frame_sets` 记录队列丢弃帧集数；`cameraN_dropped` 记录每路
实际丢弃图像数，`dropped_frames_total` 是四路之和（不是帧集数）。
`cameraN_received` 是进入录制队列策略前的图像数，`cameraN_images` 仍只统计实际写入数。
`complete` 表示落盘结束，`frames_complete=0` 表示存在图像缺失。
原有 `dropped_frame_sets` 包含队列及无效元数据等丢弃；LiDAR 自身队列策略不变，数量记录在 `dropped_lidar_batches` 和
`dropped_lidar_points`。未同步丢弃另由各个 `unsynced_*_dropped` 字段记录，
并在停止录制后的 Viewer 状态和日志中显示。

415RSV0 和 413GSV0 录制期间如有写盘队列丢帧，窗口顶部显示橙色警告，实时更新
丢弃图像总数和 cam0/1/2/3 各路数量；切换页签不会隐藏警告。首次丢帧写入日志，
不重复弹窗。停止录制后保留警告与最终计数，开始新一段录制时清零。
413GSV0 的无效帧集及输入缺路也会单独提醒，不混算为队列丢弃图像数。

`dataset.info` 中 `format=prism-dataset-v6`、`image_storage=chunk-v1`、
`camera_index=chunk-v2-with-actual-exposure`、
`lidar_storage=cartesian-mm-chunk-v2-with-time-source` 标识当前容器及索引
格式。雷达 IMU 使用 `lidar_imu_storage=tum-si-v2-with-time-source`，未录制时
为 `none`；`lidar_imu_samples` 记录
实际写入的雷达 IMU 样本数。完整模式未启用 LiDAR 时不会创建空的
`lidar.tum`，且 `lidar_storage`、`lidar_imu_storage` 都标记为 `none`。
`time_domain`/`timestamp_epoch` 使用 `rk-clock-realtime`/`unix` 或
`sensor-board-clock`/`boot` 配对，
`timestamp_policy=strict-synchronized-sensor-time` 和
`alignment=common-device-time-domain` 明确时间策略；`recording_host_*` 仅是录制作业的
主机行政时间，不参与数据对齐。录制器在数据文件关闭并检查必需流后，通过临时
文件原子提交 manifest。录制一开始即写入 `complete=0`，停止并成功关闭所有
必需流后才原子替换为 `complete=1`；失败、崩溃或必需流全被丢弃时仍为
`complete=0`。

“仅录制 IMU”不会启动图像/点云写盘线程，也不会创建 `cam*.tum`、
`lidar.tum` 或相机/点云容器。原始 RTCM 文件与录制模式无关，完整模式和
“仅录制 IMU”都会创建 `rover_rtcm.bin/.csv`、`base_rtcm.bin/.csv`。未选择
LiDAR 时还会创建 `imu0.tum`、`imu1.tum`、`time_sync.csv` 和
`dataset.info`；选择 LiDAR 时
额外创建 `lidar_imu.tum`。manifest
写入 `recording_mode=imu-only`，并把 `image_storage`、`camera_index` 和
`lidar_storage` 标记为 `none`。在已有完整数据集目录中选择覆盖时，Viewer 会
明确提示并删除旧相机与 LiDAR 索引和容器，避免残留数据被误认为本次录制内容。

## 数据集浏览

Viewer 的“数据集”Tab 可以在不打开 USB 设备的情况下选择上述目录。完整
数据集会把四路相机完整帧集、`imu0.tum`、`imu1.tum`、`lidar.tum` 和
`lidar_imu.tum` 合并为同一条按测量时间戳排序的回放时间线。播放时，相机帧显示
在“数据集”页，两路板载 IMU 同步更新“IMU”页的数值表和曲线，LiDAR 点批次
同步送入“雷达”页的点云视图，雷达内置 IMU 的当前 SI 数值也显示在该页。
因此回放数据集时无需打开 USB 设备。

当前帧栏和图像提示会显示四路实际曝光时间。可以逐帧前后移动，也可以让完整
传感器时间线按原始时间戳以 0.25x、0.5x、1x、2x、4x 或 8x 速度播放；拖动
相机帧滑块时，IMU、点云和雷达 IMU 会一起定位到该帧时间。播放速度只改变
回放节奏，不修改文件时间戳或 ROS Bag 导出结果。点击任意缩略图可在独立窗口
中放大并在四路相机之间切换。缺少容器偏移、长度或实际曝光字段的数据集会被
拒绝。仅 IMU 或无相机数据集也能直接播放其传感器时间线，并继续支持 ROS Bag
导出。

“导出 ROS Bag...”可把 v3/v4/v5/v6 数据集转换成标准 ROS1 Bag 或 ROS2
rosbag2 SQLite3 目录；详细映射见 [`rosbag-export.md`](rosbag-export.md)。

Viewer 的“验证数据集...”会在不生成 ROS Bag 的情况下完整检查数据集：v6
manifest 是否已经 `complete=1`、录制模式与必需文件是否一致、各路 Camera
索引与声明数量是否一致、IMU/LiDAR 行格式与数值是否有效、容器路径和字节范围
是否安全、JPEG 是否能解码、LiDAR 点数是否与二进制长度一致，以及两路原始
RTCM 索引是否无缺口覆盖整个二进制文件。rover 事件序号、累计丢弃字节或索引
偏移不连续都会判为错误。

当 v6 同时声明 `recording_stream_policy=all-received`、
`timestamp_policy=source-preserved-see-per-stream-flags` 和
`alignment=not-asserted` 时，按实际收到的数据检查。可选传感器的空流、
相机间帧数或时间戳不同，以及明确标记为未同步的雷达记录会报告警告，
不再因此把整个数据集判为无效。未同步记录仍保留原始时间，不推定为 UTC；
时间状态快照允许记录未同步状态和时钟来源切换。警告按流汇总未同步记录数。
旧的同步录制声明仍要求对应的同步状态和四路相机帧组一致。

这个策略不放宽文件结构检查：已声明的索引文件缺失、帧数与 manifest 不符、
字节范围越界、JPEG 无法解码、时间来源字段缺失或非法、未完成录制仍是错误。
只有表头且完全没有传感器记录的数据集也判为错误。

验证器还逐路分析时间戳。重复、倒退、超出 v6 声明的 RK
`CLOCK_REALTIME` 时间域，以及超过 1 秒或正常中位周期 100 倍的严重向前跳变
判为错误；相对本流中位周期和正常抖动显著偏大的断流间隔判为警告。报告会给出
文件、行号、前后时间戳、跳变量及每路中位/最小/最大采样间隔。由于各传感器
保留原生采样率，校验器不要求不同数据流落在同一采样时刻，也不会把合法的
1–30 FPS Camera 周期或 IMU/LiDAR 正常抖动误判为跨流不同步。
上述 `all-received` 模式中，明确标记为未同步的雷达记录可以使用自己的相对
时间，不强制落入 Unix 时间范围；行格式、同步标志及流内时间连续性仍会检查。
