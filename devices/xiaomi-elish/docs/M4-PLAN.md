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

### M4.2 桌面层 rootfs 验证（2026-12-18 实机进入 Plasma 桌面，触摸可用）

**结论**

USB rootfs 引导链路已打通：USB-C OTG 枚举 U 盘 → 按 ext4 label `elish-root` 匹配 →
`switch_root` → systemd → ArmadaOS/Plasma 桌面，**桌面触摸可用**。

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
  rootfs 写入 USB（ext4），用临时 initramfs 加载模块、挂载 rootfs 并 `switch_root`；
  正式安装流程留 M6。

**临时引导链路**

1. `fastboot boot` 自定义 boot 镜像 → kShimC 启动 Linux（`rdinit=/init`）；
2. initramfs `/init`：加载 USB PHY/DWC3 模块 → 按 ext4 label 扫描 `/dev/sd*` →
   挂载 `/newroot` → bind mount `/dev`、`/proc`、`/sys` → `chroot` → `exec /sbin/init`；
3. rootfs 为上游 ArmadaOS OCI 解包后叠加本机内核模块、elish profile 与固件，
   转成 20 GB ext4（label `elish-root`）写入 U 盘。

**关键修复（v1 → v14，共 14 轮迭代）**

| 轮次 | 现象 | 根因 | 修复 |
| --- | --- | --- | --- |
| v1–v3 | `move /dev: No such file or directory`、`exec /sbin/init` 失败 | init 用 `MS_MOVE` 搬挂载点，initramfs 里没有对应目录；根切换顺序也不符合 `switch_root` | 改用 bind mount，先 `chdir` 再 `chroot`，并在 chroot 后逐路径 `stat` 自检 |
| v4 | 一直 `waiting for USB rootfs` | `try_mount()` 成功返回 0 却被当成失败，第一次挂载失败即退出循环 | 判定改为 `== 0`，失败继续重试（90 s） |
| v5–v8 | 有机会挂到内部 UFS 的 `sda1…sda32` | 内部存储同样暴露为 `/dev/sd*` | 改用 ext4 label `elish-root` 精确匹配目标盘，并加 USB/块设备精简诊断 |
| v9–v12 | `usb devices=0`，U 盘不出现 | ① elish 的 `usb@a6f8800` 用旧绑定 `qcom,dwc3`，需 `dwc3-qcom-legacy.ko`（`dwc3-qcom.ko` 只匹配 `qcom,snps-dwc3`）；② HS PHY 是 `qcom,usb-snps-hs-7nm-phy`，需 `phy-qcom-snps-femto-v2.ko`（不是 `phy-qcom-qusb2.ko`） | initramfs 改加载这两个模块，DWC3 wrapper/core 成功绑定 |
| v13 | `gpu hw init failed: -110`，无桌面 | GPU zap 固件加载失败：`mdt_loader` 用固件名最后 3 个字符推导分段名（`b00/b01/b02`），DTB 请求 `qcom/sm8250/xiaomi/elish/a650_zap.mbn`，必须配套同名 `.b00/.b01/.b02`；此前只有上游通用版且无分段 | 改用原厂 `a650_zap.mdt`→`.mbn` + `b00/b01/b02`，GMU/SQE 亦用原厂 |
| v14 | `a650 SQE ucode is too old. Have version 93 need at least 95` | 内核要求 A650 SQE ucode ≥ 0x95（`a6xx_ucode_check_version`），原厂固件为 0x93 | 改用上游 linux-firmware 的 `a650_sqe.fw`（0x112） |

**当前产物**

- boot 镜像：`_build/elish-m4/boot-rootfs-usb-test-v14/boot-ktz-rootfs-usb-test-v14.img`
  （sha `2cb721cf…`，247 项 offline PASS，`default_index=1` / `Image-01` / 8 s 超时）；
- rootfs 镜像：`_build/elish-m4/rootfs/elish-rootfs.ext4`（20 GB，label `elish-root`，
  UUID `4ed0c231-7cf3-40ee-ab9c-6c0216dc50fd`），需整盘写入 ≥20 GB U 盘；
- initramfs 源：`_build/elish-m4/rootfs/init-rootfs.c` + `build_rootfs_initrd.py`，
  原厂/上游固件暂存于 `fw-stage/`（GPU）与 `fw-dsp/`（DSP）。

**遗留问题（当前不影响桌面触摸）**

1. **remoteproc DSP 固件缺失**：`slpi/cdsp/adsp/venus` 的 DTB 路径是厂商签名固件
   `qcom/sm8250/xiaomi/elish/*.mbn`，当前报 `request_firmware failed: -2` → 音频/传感器
   不可用，归 M5；上游通用版已备在 `fw-dsp/`，需随下一次 rootfs 重建写入。
2. **GPU SQE 版本**：v14 的修复待实机复测。
3. **内核噪声**：`DSI PLL(0) lock failed`、`disp_cc_mdss_pclk*_clk_src: orphan reparent failed: -110`、
   `pmic-spmi 0-0a/0-0b probe failed -5`、`qcom-rpmh-regulator ... smps1` 报错；目前显示与触摸
   不受影响，待排查电源/时钟树与 PMIC 复位时序。
4. **横屏桌面细节未系统化核对**：libinput 设备识别、横屏四角、10 指与手势、旋转映射仍需
   逐项确认（当前仅确认桌面触摸可用）。
5. **安装流程**：正式安装仍属 M6，USB rootfs 只是临时验证通道。

**收束状态与未完成工作（2026-12-21）**

| # | 未完成项 | 现状 | 归属 |
| --- | --- | --- | --- |
| 1 | v14 的 SQE ucode 修复复测 | 镜像已就绪（sha `2cb721cf…`），未回传实测结果 | M4.2 |
| 2 | 桌面输入系统化核对 | 已确认桌面触摸可用；libinput 设备识别、横屏四角、10 指与手势、旋转映射未逐项核对 | M4.2 |
| 3 | `ARMADA_DESKTOP_TOUCHSCREEN_CALIBRATION` 结论 | 未定（保持为空或写入矩阵） | M4.2 |
| 4 | remoteproc DSP 固件（slpi/cdsp/adsp/venus） | DTB 要厂商签名路径 `qcom/sm8250/xiaomi/elish/*.mbn`，当前 `request_firmware failed: -2`；上游通用版已备在 `fw-dsp/`，需随 rootfs 重建写入 | M5（音频） |
| 5 | 内核噪声 | `DSI PLL(0) lock failed`、`disp_cc_mdss_pclk*_clk_src: orphan reparent failed: -110`、`pmic-spmi 0-0a/0-0b probe failed -5`、`qcom-rpmh-regulator … smps1` | 后续 |
| 6 | rootfs 正式化 | 当前 rootfs 是上游 OCI 解包 + 叠加的临时镜像（含 `/var/home/armada` 用户数据、Steam 等），需要一份干净 rootfs | M6 |
| 7 | 正式安装流程 | elish 不在 kShimC disk boot 列表（`device_board_has_disk_boot()`），需补 installer 与磁盘引导 | M6 |
| 8 | TB323FU 实机回归 | 无硬件，仅完成模块/DTB 离线验证 | 待硬件 |
| 9 | M4.3 手写笔 | 无硬件 | 待硬件 |

**M4.2 验收状态**

- [x] USB rootfs → systemd → Plasma 桌面
- [x] 桌面触摸可用
- [ ] libinput 识别为 touchscreen、四角坐标、多指手势系统化核对
- [ ] `ARMADA_DESKTOP_TOUCHSCREEN_CALIBRATION` 结论（保持为空或写入矩阵）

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
