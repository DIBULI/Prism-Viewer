# 从 RK 下载原始数据集并导出 PNG 或 ROS bag

## 使用

Viewer 1.4.2 使用已连接设备的数据集传输接口下载原始文件。PNG 和 ROS bag 都在电脑上转换。
建议使用已启用数据集传输的 Agent 1.4.2 或 1.4.2。413GSV0-Mono 需要 Agent 1.4.2。

1. RK 通过 `prism-web` 录制到本机磁盘，默认 `/var/lib/prism/recordings/`。
   413 使用 Prism v6 数据集，415 使用 RAW8 数据集。
2. 在网页停止并保存，确认采集已停止。
3. 在 Viewer 中连接设备，打开 **本地数据集 → 从 RK 导出**，点击“刷新列表”。
4. 选中数据集、电脑保存目录和输出类型，点击“下载 / 导出”。

按需要选择输出类型。

- **原始数据集** 逐文件下载，保留原始编码和传感器时间戳。
- **原始数据集 + PNG 图片序列** 先下载完整原件，再在同级创建 `数据集名-png/`。413GSV0 导出彩色图像，413GSV0-Mono 导出 8 位单通道灰度图像，415 保留原生 Bayer 像素。每路相机有独立的图片和 `frames.csv`。详见[导出图片序列](image-sequence-export.md)。
- **ROS1 (.bag)** 先保存完整的 v6 原始目录，再在同级生成 `.bag`。
- **ROS2 (SQLite3)** 先保存完整的 v6 原始目录，再在同级生成 `.rosbag2/`。

下载完成后可点击“打开已下载数据集”回放。若取消 PNG 转换或磁盘空间不足，已经下载的原始目录仍会保留。
打开该目录，选择 **导出数据 → PNG 图片序列** 即可重试，无需重新下载。
下载不会修改相机参数或删除 RK 原文件。Viewer 记住保存目录，已有的文件不会被覆盖。

## 原始文件与时间

参见[数据集格式](dataset-format.md)。415 的 `camera0.pr8-stream` 至 `camera3.pr8-stream` 保留原始 B8G2 或 PRG8 数据，各路索引为 `.jsonl`。
413 的 JPEG 保存在 `camera-data-*.bin`，四路相机索引保存公共 TRIG0 时间和实际曝光。
`imu0.tum`、`imu1.tum` 保存板载 IMU 的设备时间及 SI 数据。

选中雷达时，`lidar.tum` 直接索引 `events-data-*.bin` 内的原始 16 字节点数据，
跳过协议头但不重写点；`lidar_imu.tum` 单独保存雷达 IMU。
事件 CHUNK 与 `events.csv` 还保留完整协议 payload 和录制内事件顺序。
不要只复制 `.tum` 或给 CHUNK 改名。

未外部授时时使用 Sensor Board 启动时间（`timestamp_epoch=boot`）；UTC 授时后
使用 Unix 时间。录制中时间域变化会停止并标记未完成，不用下载时间伪造测量戳。
没有同步标记的雷达包保留在原始事件中，并报告跳过计数，不进入 Viewer/ROS 测量索引。
ROS 点云沿用现有标准 `PointCloud2` 及 `offset_time`，聚合和时间单位见
[ROS bag 导出](rosbag-export.md)。不对点云做去畸变。

`manifest.json` 是 Web 录制器附加清单，`viewer_format=prism-dataset-v6` 表示新格式。
旧的 `prism-web-dataset-v1` 目录不会自动改写；没有 v6 清单或未正常结束的记录
可下载原始文件做诊断，但“下载并导出 ROS bag”会拒绝。
没有接入/收到的数据（例如未启用的 CORS、GPS 解算）不会被伪造补齐。

## 下载边界

- 复用当前 USB 连接和 SDK Client，不需要网络，不另开争用设备的会话。
- RK 采集中拒绝下载；Viewer 不会自动停止设备或争抢采集所有权。
- 下载、写盘、PNG 和 ROS bag 导出在工作线程执行，支持取消。
- 使用 64 位文件偏移、最长 256 KiB 分块，校验 CRC32、大小、文件版本和前后清单。
  文件版本是变化检测标记，不是 SHA-256；原始内容不转换。
- 失败/取消保留 `.partial-唯一后缀`，完整下载后才改成正式目录。目前不自动续传。
- 原始数据、PNG 和 ROS bag 都需要电脑磁盘空间，转换失败时已下载原始目录仍保留。
- USB 访问遵循设备现有握手和物理连接边界，不读取浏览器 Cookie，不改变 Web 认证设置。

## 验证

SDK 的 `recorded-datasets` 测试覆盖原始字节、文件变化、CRC、取消、路径与大文件边界。
Viewer 的 `rk-dataset-test` 检查 USB SDK 适配。完整数据集还应使用 Viewer 的验证功能检查，
并在导出 ROS1/ROS2 后核对相机、曝光、板载 IMU、雷达点数和时间域。

```sh
cmake --build build-linux --target prism-viewer rk-dataset-test
build-linux/rk-dataset-test
```
