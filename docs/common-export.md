# 通用目录导出 / Common directory export

在 Viewer 1.4.2 中打开“本地数据集”，选择“导出数据 → 通用目录（图片／CSV／PCD）”，再选择保存位置。支持 413GSV0、413GSV0-Mono、415RSV0、21312V0，也支持只有 IMU 或其他已录制传感器的数据集。原目录不变；新目录自动加上 `-common`，重名时追加数字。

In Viewer 1.4.2, open **Local Dataset → Export Data → Common Directory (Images / CSV / PCD)** and choose a parent folder. Conversion runs in the background with cancellation. A failed or cancelled conversion removes only its own staging directory; it does not publish a partial result or overwrite existing data.

```text
recording-common/
  export.json                  # 序列号、型号、原始元数据、数量、缺失流说明
  README.txt
  metadata/dataset.info        # 原始清单；若存在，也保留授时/到达时序文件
  metadata/imu_metadata.csv    # 若存在，保留样本 ID、同步/丢包/FSYNC 等原始字段
  cameras/camera0..3/
    frames.csv
    00000000_<timestamp>.jpg   # 413 和 21312 的 JPEG：原字节，不重新压缩
    00000000_<timestamp>.png   # 415 和 21312 的 RAW8：原生 Bayer 像素，无损
  imu/imu0.csv                 # 板载 IMU，逐个样本，不再打包
  imu/imu1.csv
  lidar/*.pcd                  # 二进制 PCD 0.7 点云
  lidar/frames.csv
  lidar/batches.csv
  lidar/imu.csv                # 雷达 IMU，逐个样本
  gnss/*.csv                   # 已记录的接收机定位、定向、质量、状态等
  gnss/sentences.csv           # 原始接收机报文及对应时序/有效性
  gnss/raw/*                   # 已记录的原始 GNSS/RTCM 文件
```

只生成有源文件的数据流；空的源文件可能对应只有表头的 CSV。缺失的传感器不会补零生成数据。`export.json` 列出数量、缺失流和全部源清单字段；原清单未知的序列号保持为空。

## 相机 / Cameras

JPEG keeps its original compressed bytes. RAW8 becomes an 8-bit grayscale PNG containing **native Bayer samples**, at the original recorded dimensions. It is not a color-rendered preview: no demosaic, crop, white balance or gamma is applied. For 21312, cam0/3 are JPEG and cam1/2 are RAW8 PNG.

Each camera has its own `frames.csv`: file, timestamp in microseconds, exposure in microseconds, gain ×1024, source frame/trigger identifiers, timing mode, dropped-frame metadata, dimensions, pixel/Bayer format, and original container byte range. Unknown fields remain empty; recorded zeros stay zero. There is no resampling, frame substitution or new synchronization claim.

## IMU

`timestamp_us` is the recorded sensor time; acceleration is **m/s²**, angular velocity is **rad/s**. Every stored sample is exported in source order, including duplicate or regressed timestamps. Their counts are reported in `export.json`. The LiDAR IMU additionally preserves recorded model, device/time type, sample ID, raw timestamp, synchronization and TAI flags when present.

## LiDAR

The [PCD 0.7 format](https://pointclouds.org/documentation/tutorials/pcd_file_format.html) uses uncompressed little-endian binary records. Each PCD groups consecutive batches within a 100 ms window, with at most 1,000,000 points; a backward timestamp or change of timing/model starts a new file. These are export windows, not a claim of physical scan boundaries. No points are filtered, reordered or transformed by extrinsics.

Standard `x/y/z` are float32 metres; `intensity` retains the recorded 0–255 reflectivity. Custom `x_mm/y_mm/z_mm` retain exact int32 source coordinates. `offset_ns` is a float64 integer offset relative to that file's `frames.csv.timestamp_us`; use it **only when `offset_valid=1`**. Livox offsets use the recorded packet interval; XT32 uses recorded signed per-point offsets. Missing point timing is marked invalid, not inferred from host arrival time.

`tag`, `batch_id` and applicable `ring/return_id/confidence` (XT32) or `line/line_valid` (Livox) are retained. `batches.csv` maps each original packet's range, timestamp and flags into its output file. Raw 64-bit timestamps are written as CSV decimal text without floating-point conversion.

## RTK/GNSS 和时间域 / Time domains

Receiver CSV files are copied unchanged, including available position, heading, quality and validity fields. `sentences.csv` contains original receiver text, even if its recorded checksum flag is false; embedded commas, quotes and line endings use CSV quoting. Raw correction streams remain available alongside their indexes.

**设备时间、录制经过时间、接收机历元不能直接当作同一 UTC。** Export preserves each clock and source synchronization metadata. `recording_elapsed_us`, `agent_received_monotonic_ms` and receiver GPS/UTC epochs keep their original meanings. No undocumented clock conversion or alignment is applied.

导出支持中文、空格路径和取消操作。像素解码、逐行 CSV 和点云写入在工作线程执行；传感器数据逐批处理，不一次性把整个数据集加载到内存。相机索引沿用已有读入上限，图片逐帧解码。导出完成前检查输入文件是否发生变化；正在录制或尚未收尾的数据集应先完成保存。
