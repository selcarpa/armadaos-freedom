# elish M4 计划：驱动共存与桌面校准

> 状态：进行中（2026-11-04 立项，2026-12-16 收束当前进展）。前置：M3 已收束——内核触摸（pmOS `nt36523` 驱动 +
> host-download 固件）已在 CSOT 实机验证，10 点触控、原生竖屏四角坐标准确；
> suspend/resume 与 kShimC runtime 触摸按 2026-11-04 决定跳过；手写笔因无硬件转入本阶段
> 待验证。
>
> 关联：[M3 完成记录](M3-NEXT-STEPS.md)、[M3 原计划](M3-PLAN.md)、[设备 README](../README.md)。

## 1. 范围与验收

M4 只包含 M3 的剩余项，不再重复已经完成的触摸 bring-up。

### M4.1 统一内核驱动共存（已完成：elish 实机通过，TB323FU 离线验证）

**问题**

当前测试内核是 elish 专用的：`CONFIG_TOUCHSCREEN_NT36523_SPI=y`，同时关闭
`CONFIG_TOUCHSCREEN_NT36536_SPI`。正式统一内核还必须支持 TB323FU（Y700 Gen5）的
NT36536；两者都匹配 `novatek,NVT-ts-spi`，且 vendor 驱动共享 `nvt_*` 全局符号，
不能简单地把两个驱动都内建。

**要做的事**

1. 给 pmOS NT36523 驱动增加独立 compatible，例如 `novatek,nt36523-ts-spi`；
   elish DTS 改用它；NT36536 继续匹配 `novatek,NVT-ts-spi`，只服务 TB323FU。
   pmOS 驱动不应再匹配 `novatek,NVT-ts-spi`，否则会抢 TB323FU 的节点。
2. 解决符号冲突，候选方案：
   - **A（推荐）** NT36523 内建，NT36536 改为 `=m`（上游默认就是模块）；TB323FU
     的 rootfs 加载模块，elish 的最小 initramfs 仍可直接使用内建的 NT36523；
   - B：NT36536 内建，NT36523 模块；elish 测试 initramfs 需要 `.ko` + `finit_module`；
   - C：给其中一份驱动重命名 `nvt_*` 符号，两者都内建；最干净但维护成本高；
   - D：用 `KERNEL_OVERLAYS` 分别构建 elish / TB323FU 内核；不是真正的统一内核。
3. 构建并验证：一份内核同时生成 elish/TB323FU 的 DTB 和触摸驱动；检查 modpost、
   duplicate symbol、模块加载；有 TB323FU 硬件时做触摸回归，没有硬件时至少做构建、
   DTB 绑定和模块加载验证。

**验收**

- elish 使用 NT36523、TB323FU 使用 NT36536，互不抢节点；
- 统一内核构建无 duplicate symbol/modpost 错误；
- elish 触摸 10 点、原生竖屏四角坐标不回归；
- TB323FU 触摸不回归（硬件或离线验证）；
- config、DTS、patch series、测试和文档同步更新。

**进展（2026-11-04 至 2026-12-16）**

- 分支 `feat/elish-m4`（M4.1 提交 `033214a`，随后已合并上游 `d3b3c25`，合并提交 `cce6f943`）新增
  `0771-input-nt36523-use-distinct-compatible.patch`：
  - pmOS 驱动只匹配 `novatek,nt36523-ts-spi`；
  - elish DTS 改用该 compatible；
  - `CONFIG_TOUCHSCREEN_NT36536_SPI=m`，NT36523 保持 `=y`。
- 统一内核构建通过：NT36523 内建、NT36536 模块；elish DTB 绑定新 compatible，
  Baldur/TB323FU display DTB 仍是 `novatek,NVT-ts-spi`；`nt36536_ts.ko` 无未定义的
  `nvt_*` 符号，vermagic 7.2.6。
- 已合并上游 `d3b3c25`（469 个提交）：保留上游 TB710FU/SM8650 枚举并追加
  ELISH/SM8250；合并后的 kShim 84 项 host 测试通过；elish runtime 已用新源码重建
  （sha `088d7673…`）。
- 2026-12-17：合并前的统一内核镜像
  `_build/elish-m4/boot-touch-test-v9-unified/boot-ktz-touch-test-v9-unified.img`
  （sha `5a3f4ae9…`）已在 CSOT 实机验证触摸通过（10 点、原生竖屏坐标）；手写笔按计划暂不测试。
- 合并后的内核已用干净工作目录全量编译通过（356 项补丁全部应用）：NT36523=y、
  NT36536=m，elish DTB 绑定 `novatek,nt36523-ts-spi`。新回归镜像：
  `_build/elish-m4/boot-touch-test-v9-unified-merged/boot-ktz-touch-test-v9-unified-merged.img`
  （sha `ed79b3d0…`，247 项 offline PASS，runtime `088d7673…`）。
- **2026-12-17 实机结果**：合并后镜像触屏可用、10 指正常、原生竖屏四角坐标正常；
  手写笔按计划暂不测试。M4.1 收束：**elish 实机通过**；**TB323FU 无硬件，仅完成
  模块构建/无未定义 `nvt_*` 符号/DTB 绑定离线验证，实机回归未做**。
- 固件下载的验证方法：当前测试 init 在 init 启动后 8 s 和 22 s 各 dump 一次 kmsg，
  22 s 那段应包含 `Update firmware success!`（或 `Download Firmware failed` 等失败
  信息）；触摸在约 20 s 后可用本身也证明 host-download 固件已成功加载。
- 分支已推送到 fork：`origin/feat/elish-m4`。
- TB323FU：模块和 DTB 绑定已离线核对；实机触摸回归待硬件。

### M4.2 桌面层 rootfs 验证（准备中）

**现状**

已证明的是 evdev 原始坐标与原生竖屏 1600×2560 scanout 一致、四角对齐；尚未证明
2560×1600 横屏桌面下 KWin/libinput 的旋转和映射正确。

**rootfs 来源（2026-12-17 核对）**

- 本仓库不携带 rootfs。系统镜像沿用上游 [ArmadaOS](https://github.com/armada-os/armada)
  的 bootc 基础：`Containerfile` 以 `quay.io/fedora/fedora-bootc:44` 为基础，叠加
  ArmadaOS 包（`ghcr.io/mydanyi/armada/pkg` / `ghcr.io/armada-os/armada/pkg`）；
  `just build` 产出的是 bootc OCI 镜像，**不是可直接刷平板的镜像**。
- 上游预构建 rootfs 来源：
  1. OCI bootc 镜像 `ghcr.io/armada-os/armada:testing`：arm64，2026-12-16 版本
     `20261216.a3e3e42`，约 6.77 GB 压缩、128 层；
  2. 上游 release 磁盘镜像 `https://downloads.armadaos.dev/release/armada-20260926.img.gz`
     （约 6.27 GB）：btrfs 里的 OSTree 部署；TB323FU 安装器的
     `tools/install/distros/armada.sh` + `rootfs/armada/build-rootfs.sh` 使用它，
     把部署和 `/var` 拷成普通 ext4 root，移除其内核，换成本机内核模块/固件。
- elish 尚无安装流程，kShimC 的 disk boot 目前不含 ELISH
  （`device_board_has_disk_boot()` 只含 TB322FC/TB323FU/TB710FU）。M4.2 临时验证路径：
  rootfs 写入 USB（ext4；elish DTS 有 USB-C OTG/USB2，内核有 USB storage/ext4，
  `dwc3-qcom` 为模块），用临时 initramfs 加载模块、挂载 rootfs 并 `switch_root`；
  正式安装流程留 M6。

**M4.2 准备进度（2026-12-17）**

- 已拉取并解包上游 OCI `ghcr.io/armada-os/armada:testing`（Armada
  `20261216.a3e3e42`，arm64）；解包后 rootfs 约 14 GB。
- 已叠加：
  - `system_files/usr/libexec/armada/device-env` 和 `xiaomi-elish.conf`；
  - 合并后 kernel 的 7.2.6 modules；
  - `novatek_nt36523_k81a_fw02.bin` / `fw01.bin` 触摸固件。
- 已生成 20 GB ext4 rootfs（label `elish-root`）：
  `_build/elish-m4/rootfs/elish-rootfs.ext4`。
- 已构建临时 initramfs：
  - 加载 `phy-qcom-qusb2.ko`、`dwc3-qcom.ko`；
  - 等待 USB ext4 rootfs，挂载后 `switch_root` 到 `/sbin/init`；
  - 同时携带触摸固件与 a650 GPU 固件，避免早期 probe 失败；
  - `_build/elish-m4/rootfs/initramfs-rootfs.cpio.gz`。
- 已打 USB 测试 boot 镜像：
  `_build/elish-m4/boot-rootfs-usb-test/boot-ktz-rootfs-usb-test.img`
  （sha `29131c3f…`，247 项 offline PASS）。

**剩余验证**

1. 用户将 `elish-rootfs.ext4` 写入 ≥20 GB 的 USB 盘（整盘写入，会清空该盘）；
2. 插在 elish USB-C 口，`fastboot boot` 上面的 boot 镜像；
3. 观察 `TOUCHTEST: rootfs:` 日志：找到 USB rootfs 后启动 systemd/桌面；若一直
   `waiting for USB rootfs`，先排查 USB-C OTG host 供电/角色切换；
4. 进入 Plasma 桌面后验证 libinput、横屏四角、10 点和手势，再决定校准矩阵。

**要做的事**

1. 准备可启动的 Linux rootfs：优先 M6 的安装流程；在此之前可用临时 USB rootfs
   （需先确认 elish USB-C host 模式）。
2. 验证输入栈：
   - `libinput list-devices` 把 `NVTCapacitiveTouchScreen` 识别为 touchscreen；
   - `libinput debug-events` 四角、中心轨迹正确；
   - udev 的 `ID_INPUT_TOUCHSCREEN` / `ID_PATH` 正常。
3. 验证横屏桌面：Plasma/KWin 下点按、拖拽、双指滚动/缩放；确认
   `ARMADA_PANEL_ORIENTATION=right` 已被 compositor 正确处理。
4. 决定校准矩阵：
   - 横屏下完全对齐 → `ARMADA_DESKTOP_TOUCHSCREEN_CALIBRATION` 保持为空；
   - 出现 90° 旋转、轴交换或偏移 → 生成矩阵写入 `xiaomi-elish.conf`；
   - 扩展 `tests/desktop-touchscreen-test.sh` 覆盖最终结论。
5. 把 `device-env` 的 elish profile、测试和文档整理进正式分支。

**验收**

- 横屏桌面触摸位置与手指一致，四角无偏移；
- libinput 识别为 touchscreen，KWin/Plasma 点击、拖拽、双指滚动/缩放正常；
- 校准矩阵有明确结论（空或具体值），并有测试覆盖。

**阻塞与风险**

- 目前没有可启动的桌面 rootfs；正在准备临时 USB 方案；
- 需确认 elish USB-C OTG 能带 USB 盘（供电/角色切换）；
- 上游 rootfs 与本 fork 的 elish profile/模块不同，需要叠加和筛选；
- 正式安装流程仍属 M6。

### M4.3 手写笔（无硬件，待验证）

pmOS `nt36523` 驱动已支持笔，笔 DTB 测试镜像已备：

`_build/elish-m3-pmos/boot-touch-test-v9-pmos-pen/boot-ktz-touch-test-v9-pmos-pen.img`

当前无手写笔硬件，暂不验证，不阻塞 M4.1/M4.2。硬件到位后验证 hover、压感、倾斜、
侧键，并补桌面 tablet 行为。

## 2. 非目标

以下不属于 M4：

- suspend/resume、kShimC runtime 触摸：M3 已决定跳过；
- 音频：M5（CS35L41 ×4 + WCD938x + ALSA UCM）；
- 充电/电量、WiFi/BT、相机节点、安装流程与 OTA：M6；
- 触摸压力曲线调优、第三方笔兼容矩阵。

## 3. 建议顺序

1. **M4.1 驱动共存**：纯内核工作，不依赖 rootfs，先把测试内核推进到正式统一内核；
2. **M4.2 桌面层**：等 rootfs 就绪后验证横屏旋转与校准；
3. **M4.3 手写笔**：等硬件。

## 4. 参考

- [M3 完成记录](M3-NEXT-STEPS.md)：pmOS 适配、固件、实机触摸结果、测试镜像。
- [M3 原计划](M3-PLAN.md)：原 M3 验收与历史排期。
- [设备 README](../README.md)：M3/M4 状态与构建入口。
- pmOS 驱动/固件来源见 M3 完成记录 §3。
