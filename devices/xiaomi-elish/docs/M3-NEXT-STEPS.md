# elish M3 完成记录（含遗留项）

> 状态：**M3 已收束（2026-11-04）**。内核触摸已实机验证通过；suspend/resume 与
> kShimC runtime 触摸按决定跳过；手写笔因无硬件待验证。剩余的统一内核驱动共存、桌面层
> rootfs 校准已转入 **M4**，见 [M4-PLAN.md](M4-PLAN.md)。
>
> 本页保留 M3 的调研、固件结论、调试过程和实机结果，供 M4 及后续参考；不再作为
> “下一步”文档维护。
>
> 关联文档：[M4-PLAN.md](M4-PLAN.md)（当前计划）、[M3-PLAN.md](M3-PLAN.md)（原计划）、
> [M2-PLAN.md](M2-PLAN.md)、[设备 README](../README.md)。

## 0. 结论先行

1. **最可能的根因不是 IRQ 极性，而是缺失的触屏固件。** elish 的 Novatek NT36523 是
   “no flash”控制器：它没有可独立运行的固化应用固件，必须由 host 在每次启动时下载
   `nt36523-{csot,boe}.bin`。M3-PLAN 2.3 的“先依赖 IC 内已有固件”假设不成立。
   `wip/elish-m3` 的驱动确实 probe 成功并注册了 input 设备，但随后
   `request_firmware()` 失败，控制器没有事件固件，因此“有设备、无事件”。
2. postmarketOS 已经在同一块板子上把**触屏和手写笔**跑通（kernel 7.2.0，wiki 标注
   Touchscreen / Stylus 均为 Works）。它提供了可用的固件包和一份独立的
   `nt36523` 驱动实现，可直接对照/移植。
3. 已准备离线测试镜像：旧版 `v8`/`v9`（合并前的 `kernel-irqfix`，`GPIOD_IN` +
   `EDGE_RISING`），以及 2026-11-04 从当前源码重建的 `v9`（合并后的 7.2.6，0761 的
   `LEVEL_LOW`）。两者都带固件和 8 秒 kmsg dump，可做 A/B，区分“固件下载失败”
   “IRQ 不触发”“事件有但坐标错”。
4. 如果固件修复后仍无事件，再处理 IRQ 触发类型/CS 模式；最后才考虑移植 pmOS 驱动
   或复用上游 `nt36532` 驱动。kShimC runtime 触屏仍应作为独立阶段，不阻塞 Linux
   触屏/笔的交付。

### 0.1 2026-11-04 上游合并后的复审

- `port/elish` 已合并 `origin/main`（merge `a5d0113`，53 个上游提交）。**上游没有新增
  elish 或 elish touch 代码**，也没有改动 `sm8250-xiaomi-elish-*`；M3 的固件结论不变。
- 与 M3 相关的新增：
  - TB710FU（SM8650）的 `0720`–`0722` NT36532 触摸驱动。它实际上是 Novatek vendor
    驱动，chip trim 表**同时包含 NT36523/NT36523N**（与 `nt36536` 同一张表），但只
    match `novatek,nt36532-ts-spi`、只编译为模块，而且 `tp_compare_ic()` 把固件名
    硬编码为 `novatek/novatek_nt36532_fw.bin`，不读 DT 的 `firmware-name`。因此它不能
    直接给 elish 用，但可以作为 P1 的一个备选。
  - 新的 `KERNEL_OVERLAYS` 机制（[overlays/README.md](../../../packages/kernel/overlays/README.md)），
    默认构建不变；elish 目前仍走默认 `dts/`，不需要 overlay。
  - TB710FU 的固件策略：proprietary 触摸固件**不入库**，由用户从本机
    `/vendor/firmware/novatek_ts_fw.bin` 提取到 `/usr/lib/firmware/novatek/...`
    （见 [TB710FU README](../../lenovo-tb710fu/README.md#固件)）。elish 应采用同样的
    策略；pmOS 的固件仓库只用于本地验证。
- 分支复审：把 `wip/elish-m3` rebase 到 `port/elish`，生成了 `feat/elish-m3`
  （HEAD `dc39dde`，10 个提交；WIP 原有 10 个，`d192f08` 因 `port/elish` 已有 `M3-PLAN.md` 被跳过；`dc39dde` 修复了 0760 的 hunk 头计数）。
  冲突与处理：
  - `system_files/usr/libexec/armada/device-env`：TB710FU 与 elish 两个 profile 合并，
    compatible 分派用 `case` 同时匹配 `lenovo,elden` / `lenovo,tb710fu` /
    `xiaomi,elish`；
  - `tests/desktop-touchscreen-test.sh`：TB710FU 与 elish 的测试块并存；
  - `packages/kernel/patches/series`：上游已占用 `0224`（DPU inline rotation），
    elish 的两个补丁改号为 `0760` / `0761`，放在 TB710FU 段之后。
  验证：`bash tests/desktop-touchscreen-test.sh` 通过；
  `python3 -m unittest discover -s devices/xiaomi-elish/tests` 7/7 通过。
  **内核尚未重编**：补丁编号/顺序已修，但需要在 7.2.6 + 新 series 上做一次全量构建确认。
  另需注意：M3 把 `CONFIG_TOUCHSCREEN_NT36536_SPI` 改成 `=y`，而上游新增的
  `CONFIG_TOUCHSCREEN_NT36532_SPI=m` 与它共享 vendor 全局符号（上游默认两者都是
  `=m`）。全量构建要确认 modpost/链接不冲突；若冲突，测试内核可关闭未用的 NT36532
  或改回模块加载。
- 对 P0 的影响：v9 镜像基于合并前的 `kernel-irqfix`/DTB，**仍然有效**（上游没有改
  `nt36536` 或 elish DTS），可以直接作为第一步实机验证；后续产物应从
  `feat/elish-m3` 重编内核再打包。
- 对 P1 的影响：除了 pmOS 的 `nt36523` 驱动，现在多了“复用上游 `nt36532` 驱动”的选项。
  后者在统一内核里、chip 表支持 NT36523，但对 elish 仍需新增 compatible、把硬编码
  固件名改成 DT `firmware-name`（或按面板选择）、解决模块加载/最小 initramfs 的问题。
  综合看，pmOS `nt36523` 仍然更贴近 elish；上游 `nt36532` 适合作为“不想再引入第三份
  驱动”的候选。

### 0.2 pmOS nt36523 适配实验（2026-11-04）

按“FW info is broken / 触摸无事件”的实机结果，已把 postmarketOS 的 NT36523
驱动和 DTS 接法移植到独立分支 `wip/elish-m3-pmos`（HEAD `a9a52e5`）：

- 导入 `drivers/input/touchscreen/nt36523/`（去掉无法在 7.2.6 编译的 MTK SPI 分支）；
- DTS 改为 pmOS 的方式：GPIO CS（gpio11）、`novatek,swrst-n8-addr = <0x03F0FE>`、
  GPIO39 active-low + `EDGE_RISING`、panel follower；第一版先关掉笔；
- 测试内核内建 NT36523 并关闭 NT36536，避免两份 vendor 驱动的全局符号冲突
  （这版测试内核不支持 TB323FU，生产内核需要另行解决共存）；
- 测试 init 改为在 8 s 和 22 s 各 dump 一次 kmsg：该驱动在 probe 后 14 s 才下载固件。

镜像：`_build/elish-m3-pmos/boot-touch-test-v9-pmos/boot-ktz-touch-test-v9-pmos.img`
（sha `7e922f95…`，157,274,112 B，247 项 offline PASS）。预期状态条只有
**一个黄色触摸设备块**（无青色笔块）；20 s 后应出现 `Update firmware success!`，
触摸出现十字和坐标日志。若仍失败，下一步是在该驱动里 dump raw `point_data`
与 `EVENT_BUF_ADDR`。

### 0.3 实机结果：内核触摸通过（2026-11-04）

pmOS 适配镜像已在 CSOT 实机验证：

- **触摸正常，能打印坐标，10 点同时识别**；不再出现 `FW info is broken`；
- **原生竖屏（1600×2560）测试界面下坐标准确、四角对齐**；因此
  `ARMADA_DESKTOP_TOUCHSCREEN_CALIBRATION` 可以保持为空。桌面是 2560×1600 横屏
  （`ARMADA_PANEL_ORIENTATION=right`），仍需在 rootfs/KWin 下确认 compositor 旋转后
  触控仍对齐，不能只凭竖屏测试下结论；
- 镜像：`_build/elish-m3-pmos/boot-touch-test-v9-pmos/boot-ktz-touch-test-v9-pmos.img`
  （sha `7e922f95…`，247 项 offline PASS）；
- 结论：NT36523 确实是 no-flash + host-download，pmOS 的驱动/DTS/固件路径就是正确方向；
- 手写笔镜像已准备（同一内核，DTB 加 `novatek,pen-support`/`wgp-stylus`）：
  `_build/elish-m3-pmos/boot-touch-test-v9-pmos-pen/boot-ktz-touch-test-v9-pmos-pen.img`
  （sha `e44385e3…`），**待验证**；当前无手写笔硬件，先记为待验证问题，不阻塞触摸/校准。

**2026-11-04 范围决定**：suspend/resume 与 kShimC runtime 触摸暂不做，标记跳过；
手写笔因无硬件待验证。M3 已完成；剩余两项（**统一内核驱动共存**和**桌面层 rootfs 验证**）
已转入 [M4-PLAN.md](M4-PLAN.md)。

当前测试内核关闭了 NT36536（避免两份 vendor 驱动符号冲突），因此**还不适合
TB323FU**。正式统一内核需要：

1. 给 NT36523 驱动一个独立 compatible（例如 `novatek,nt36523-ts-spi`），elish DTS
   改用它，保留 `novatek,NVT-ts-spi` 给 TB323FU 的 NT36536；
2. 解决两份 vendor 驱动的全局符号冲突：优先把 NT36536 保持 `=m`（上游默认），
   NT36523 内建，或把 NT36523 也做成模块并放进 rootfs/initramfs；
3. 在统一内核构建上同时验证 elish 与 TB323FU。

## 1. README / M3-PLAN 里的 M3 范围

M3 = 触屏与手写笔，分三层：

| 层 | 验收 | 依赖 |
|---|---|---|
| Linux 内核 | `/dev/input/event*` 出现 `NVTCapacitiveTouchScreen` / `NVTCapacitivePen`；10 点、四角坐标、笔压力/倾斜/按键；suspend/resume 正常 | 当前 M2 镜像即可验证 |
| 桌面 | libinput 识别 touchscreen/tablet；KWin 校准矩阵；Plasma 点击/拖拽/缩放；绘图应用压感 | 需要可启动 rootfs（M6 安装流程或 M4 临时介质） |
| kShimC runtime | 菜单里触摸选择/翻页/确认；失败回退按键 | 独立阶段（原计划 3–5 天） |

原计划把工作拆成 M3.1–M3.7。2026-11-04 收束时：M3.1（DTS+驱动）和 M3.2（evdev
测试 initramfs）已完成；M3.3 的 profile 已完成、桌面矩阵转 M4；M3.4 手写笔转 M4（无硬件）；
M3.5 电源、M3.6 runtime 跳过；M3.7 文档完成。

## 2. `wip/elish-m3` 已经做到哪一步

分支相对 `port/elish` 的 merge-base（`a53a2b0`）有 10 个提交：

- `d7d5e30` 新增 `sm8250-xiaomi-elish-touch.dtsi`：`spi4`、GPIO8/9/10、CS GPIO11、
  IRQ GPIO39、19.2 MHz、`novatek,NVT-ts-spi`、panel follower、无 reset；
- `fa6d939` 新增 `init-touch-test.c`（evdev 枚举/画点/原始坐标/笔）与
  `xiaomi-elish.conf`，并让 `device-env` 按 model / `xiaomi,elish` compatible 选择；
- `686d66e` 扩展 `tests/desktop-touchscreen-test.sh`；
- `2a7d72d`、`61eba74`、`292a777` 改进测试 init 的屏幕诊断（状态条、设备数、事件计数）；
- `32ea65b`（原 0224，rebase 后为 `0760`）把驱动
  `devm_gpiod_get(dev, "irq", GPIOD_OUT_LOW)` 改成 `GPIOD_IN`；
- `74472e6`（原 0225，rebase 后为 `0761`）让驱动按 `gpiod_is_active_low()` 选择
  `IRQ_TYPE_LEVEL_LOW`；
- `4e81648` 在测试 init 里 dump `debugfs/gpio` 的 gpio-39 与 `/proc/interrupts`。

已知实验结果（来自 M3-PLAN 收束记录与本机 `_build/elish-m3` 产物）：

- SPI 能完成 chip trim/probe；
- GPIO39 被配置为输入，DTS 标为 active-low；
- input 设备能注册（`NVTCapacitiveTouchScreen` 等）；
- **没有任何触摸事件上报**；
- v7 测试镜像（`kernel-irqlow`，LEVEL_LOW）已构建；本机没有留下实机 dmesg（是否启动过未记录）。

`_build/elish-m3` 中关键产物的对应关系：

| 目录 | 内核配置 | 说明 |
|---|---|---|
| `kernel/` | 10-30 构建，DTB 含 touch 节点，`irq-gpios` 标志 `0x00`（active-high） | v6 的 DTB 来源；其 Image 未用于 v6/v7 |
| `kernel-irqfix/` | 原 0224（`GPIOD_IN`）+ 默认 `EDGE_RISING` | v6 使用（合并前） |
| `kernel-irqlow/` | 原 0224 + 0225（`LEVEL_LOW`） | v7 使用（合并前） |

## 3. 新证据：postmarketOS 已跑通 elish 触屏和笔

### 3.1 设备状态

postmarketOS wiki 的 Xiaomi Pad 5 Pro (xiaomi-elish) 页面（2026-10-15 修订，
kernel `7.2.0_git20261010`）明确标注：

- **Touchscreen: Works**
- **Stylus: Works**（`NVTCapacitivePen` 由 `NVTCapacitiveTouchScreen` 暴露；
  笔的侧键经蓝牙发送 Page Up/Page Down）

这说明 elish 的触屏在 mainline 类内核上并非“无解”，只是 ArmadaOS 目前的
`nt36536` 驱动 + 缺固件组合没有跑通。

### 3.2 固件是可获得的，而且必须下载

pmOS 的软件包 `firmware-xiaomi-elish-touchscreen`（20240917-r2，license proprietary）
把固件装到 `/usr/lib/firmware/novatek/`，来源仓库：

- <https://github.com/lujianhua/xiaomi-elish-firmware>
- 固定 commit `51e9ac8cd91d88de43fb016530b9421a2713467a`
- 文件：`novatek/nt36523-csot.bin`、`novatek/nt36523-boe.bin`，各 **196,608 B**

本机下载并核对（2026-11-02）：

| 文件 | 大小 | sha256 |
|---|---|---|
| `nt36523-csot.bin` | 196,608 | `2adb8203ff98c6f58a8ca1c2f5f852c7ff292fee79525c3cd7309e10f73d934c` |
| `nt36523-boe.bin` | 196,608 | `4081e15c4b34b4eb34d1d8c02c7dbb16927d20acc435bea14700dc599e562aad` |

pmOS 的 `linux-postmarketos-qcom-sm8250` 驱动 Kconfig 直接写明：
`TOUCHSCREEN_NT36523_SPI` 是 **“Novatek NT36523 no flash SPI driver”**。
“no flash”意味着控制器没有可自行启动的应用固件，host 每次启动都必须下载；
这正好解释“trim/probe 成功、input 设备出现、但没有事件”。

> 注意：官方固件包的 `vendor/firmware` 里只找到 `NT36xxx_MP_Setting_Criteria_*.csv`，
> 没有 `novatek_nt36523_k81a_fw*.bin`；本次也没有在 stock boot ramdisk、persist、
> cust、super 的 vendor/odm 中定位到这两个 bin。pmOS 的固件仓库是目前可靠的来源。
> 若要在 ArmadaOS 中分发，需要单独确认许可（见 §7）。

### 3.3 pmOS 的工作实现与当前 WIP 的差异

pmOS 的 elish DTS（`sm8250-xiaomi-elish-common.dtsi`）里触摸节点：

```dts
&spi4 {
	status = "okay";
	pinctrl-names = "default";
	pinctrl-0 = <&qup_spi4_data_clk &qup_spi4_cs_gpio>;
	cs-gpios = <&tlmm 11 GPIO_ACTIVE_LOW>;
	touchscreen: touchscreen@0 {
		compatible = "novatek,NVT-ts-spi";
		reg = <0>;
		status = "disabled";
		spi-max-frequency = <19200000>;
		irq-gpios = <&tlmm 39 GPIO_ACTIVE_LOW>;
		pinctrl-names = "default", "sleep";
		pinctrl-0 = <&ts_default>;
		pinctrl-1 = <&ts_sleep>;
		panel = <&display_panel>;
		novatek,pen-support;
		novatek,wgp-stylus;
		novatek,swrst-n8-addr = <0x03F0FE>;
		novatek,spi-rd-fast-addr = <0x03F310>;
	};
};
```

板级 DTS 再启用并设置固件：

```dts
&touchscreen {
	firmware-name = "novatek/nt36523-csot.bin"; /* BOE: nt36523-boe.bin */
	status = "okay";
};
```

与 `wip/elish-m3` 的差异（按重要性）：

| 项 | WIP | pmOS（已工作） | 影响 |
|---|---|---|---|
| 固件 | 缺失；`firmware-name` 指向 `novatek/novatek_nt36523_k81a_fw02.bin` | 必带 `nt36523-csot/boe.bin` | **最可能根因** |
| IRQ 触发 | 0225 改为 `IRQ_TYPE_LEVEL_LOW` | `IRQ_TYPE_EDGE_RISING`（`INT_TRIGGER_TYPE`） | v7 可能选错触发类型 |
| IRQ GPIO | `GPIOD_IN`（0224） | `GPIOD_IN`（`devm_gpiod_get_optional`） | 已一致 |
| CS | 原生 CS：`pinctrl-0 = <&qup_spi4_data_clk>, <&qup_spi4_cs>` | GPIO CS：`cs-gpios = <&tlmm 11 GPIO_ACTIVE_LOW>` + `qup_spi4_cs_gpio` | 次要；trim 已证明原生 CS 可读 |
| pinctrl | `input-enable + bias-pull-up` | `drive-strength=8 + bias-pull-up`；sleep 状态 | 次要 |
| `swrst-n8-addr` | 未写（驱动用 trim 表内地址） | 显式 0x03F0FE | 次要 |
| 驱动 | `nt36536`（TB323FU 导入，3775 行 vendor 风格） | `nt36523`（1919 行，独立目录，`nt36523_ts.ko`） | 若固件不够再评估移植 |
| 固件加载时机 | probe 后立即排队（delay 0） | boot 后 14 s；resume 时重新下载 | 测试时留足时间即可 |

另外，pmOS 的 `nt36523` 驱动在 probe 中会做 `nvt_gpio_config()`、`nvt_eng_reset()`、
等待 panel、chip trim、注册 input，再请求 IRQ；`Boot_Update_Firmware` 会调用
`nvt_update_firmware()` 并 `nvt_get_fw_info()`。当前 `nt36536` 驱动的 probe 流程类似，
但 firmware 文件缺失时只记录错误并继续。

### 3.4 上游状态

2026-07/09 的 `sm8250-xiaomi-enuma`（Mi Pad 5 Pro 5G）补丁系列明确写着：
fingerprint、PCIe2/modem 和 **touchscreen** “depend on bindings that are not upstream
yet and will follow separately”。因此不能指望直接升级 mainline 就获得 elish 触屏节点；
需要 ArmadaOS 自己维护 DTS/驱动（或跟随 pmOS 的实现）。

## 4. 重新判定根因（按可能性排序）

1. **固件缺失（高）**：NT36523 无 flash，必须有 host-download 固件。WIP 的
   `firmware-name` 文件不在 initramfs/rootfs，`request_firmware()` 失败；控制器停在
   ROM/测试固件，input 设备存在但无事件。
2. **IRQ 触发类型（中）**：v7 用 `LEVEL_LOW`，pmOS 用 `EDGE_RISING`；两者对
   active-low 线的语义不同。v6 的 `EDGE_RISING` 也没有固件，因此不能据此排除。
   首选先按 pmOS 的 `EDGE_RISING` 测。
3. **SPI CS 模式（低）**：原生 CS 已能完成 trim/probe；如果固件下载（大量写）失败，
   再切到 pmOS 的 GPIO CS。
4. **驱动实现差异（低–中）**：`nt36536` 与 `nt36523` 同源但版本不同；pmOS 驱动包含
   `swrst-n8-addr`、`get_fw_info`、resume 重下载等细节。固件修复后仍无事件时再对照。

## 5. 建议的下一步顺序

### P0：用 v9 验证“固件缺失”假设（已完成，2026-11-04 实机触摸通过）

v9（2026-11-04 当前源码重建版）：

| 输入 | 值 |
|---|---|
| 内核 | `_build/elish-m3-current/kernel/lib/modules/7.2.6/vmlinuz`（sha `1d79d8a6…`，64,576,000 B；7.2.6 + 296 个补丁，含 0760 修复） |
| DTB | `_build/elish-m3-current/kernel/lib/modules/7.2.6/dtb/qcom/sm8250-xiaomi-elish-csot.dtb`（`f54e25f8…`，touch 节点 active-low） |
| initramfs | `_build/elish-m3-current/initrd/init-touch-fw-v3.cpio.gz`（443,992 B，sha `d9329f1d…`，含两个固件 + 8 s kmsg dump） |
| runtime | `_build/elish-m3-current/runtime/kShimC.bin`（sha `7dc1a7f5…`，4 MiB；与合并提交验证值一致） |
| 输出 | `_build/elish-m3-current/boot-touch-test-v9/boot-ktz-touch-test-v9.img`（157,274,112 B，sha `c70a6806…`，247 项 offline PASS） |

> 新版来自 **合并后的 `feat/elish-m3`**，因此带 0761（`IRQ_TYPE_LEVEL_LOW`）；旧版 v9
> （`_build/elish-m3/boot-touch-test-v9/boot-ktz-touch-test-v9.img`，sha `40e93af2…`）
> 使用合并前的 `kernel-irqfix`（`EDGE_RISING`），保留作 A/B 对照。
> 想先复现 pmOS 的已知工作配置，跑旧版；想验证当前分支 + 合并后内核，跑新版。

执行（新版）：

```sh
fastboot boot _build/elish-m3-current/boot-touch-test-v9/boot-ktz-touch-test-v9.img
```

旧版对照：

```sh
fastboot boot _build/elish-m3/boot-touch-test-v9/boot-ktz-touch-test-v9.img
```

8 秒后屏幕会打印 `TOUCHTEST: KMSG …` 中匹配 `nvt/novatek/firmware/gpio-39/tlmm/spi4/touch`
的行。判读：

| 现象 | 结论 | 下一步 |
|---|---|---|
| 出现 `Update firmware success` 且触摸有事件、状态条白色计数增长 | 固件假设成立 | 进入 P2（坐标/校准/笔） |
| 出现 `update_firmware_request failed` / `Download Firmware failed` | 固件未加载或格式/路径不对 | 检查 initramfs 路径、文件名、`fw_name`；必要时改 DTS 指向 `nt36523-csot.bin` |
| 固件成功但仍无事件 | IRQ 或驱动问题 | 对照 §3.3，先试 `EDGE_FALLING`/GPIO CS，再移植 pmOS 驱动 |
| 无固件日志、gpio-39 行显示 input/irq 但 `/proc/interrupts` 计数不增长 | IRQ 未触发 | 试 GPIO CS + `EDGE_RISING`；检查 pinctrl/中断号 |
| 有事件但坐标错/只半边 | 轴/旋转/分辨率 | P2 校准矩阵 |

v8（`…-v8.img`，sha `53b53d7a…`）是不带 kmsg dump 的对照版本；一般直接用 v9。

> 使用时只通过 `fastboot boot` 临时启动，不写分区；NT36523 是 no-flash 控制器，
> 固件在 SRAM/RAM 中运行，正常不会持久改写触摸 IC。仍建议先确认设备已解锁 bootloader。

### P1：如果 P0 不够，按最小改动逐步缩小范围

1. **保留固件，切回 v6 的 active-high DTB + `EDGE_RISING`**（v6 的 DTB
   `_build/elish-m3/kernel/sm8250-xiaomi-elish-csot.dtb`）排除极性因素。
2. **试 GPIO CS**：把 WIP dtsi 的 `spi4` 改为 pmOS 的
   `cs-gpios = <&tlmm 11 GPIO_ACTIVE_LOW>` + `qup_spi4_cs_gpio`，并确认 pinctrl
   不再使用 `qup_spi4_cs`。
3. **复用上游 `nt36532` 驱动（新选项）**：它已在统一内核中，chip trim 表支持
   NT36523/NT36523N；需要给 `of_match_table` 增加 elish 专用 compatible
   （例如 `novatek,nt36523-ts-spi`），把 `tp_compare_ic()` 的硬编码固件名改为读
   DT `firmware-name`（CSOT/BOE 两个文件），并解决模块加载（最小 initramfs 没有
   rootfs；可把 `.ko` 放进 initramfs 后 `finit_module`，或为该测试内核改成内建）。
   它只匹配 `novatek,nt36532-ts-spi`，不会和 `nt36536` 抢；但 12k 行 vendor 代码、
   TB710FU 专用逻辑较多，长期维护性不如 pmOS 驱动。
4. **对照 pmOS 驱动**：新增独立的 `drivers/input/touchscreen/nt36523/`
   （`CONFIG_TOUCHSCREEN_NT36523_SPI`，模块名 `nt36523_ts`），用不同的 compatible
   （例如 `novatek,nt36523-ts-spi`）避免与 TB323FU 的 `nt36536` 驱动抢
   `novatek,NVT-ts-spi`；elish DTS 改用该 compatible。它直接解析 `firmware-name`，
   并且是 pmOS 上已验证工作的实现。
5. **仅在内核层修**：如果不想引入第二份驱动，把 pmOS 的
   `nvt_get_fw_info()`、`swrst-n8-addr`、resume 重下载、GPIO CS 支持逐条对照进
   `nt36536`；但改动面更大，回归风险高。

### P2：坐标、10 点、笔（触摸已通过，继续做笔与校准）

- 坐标/10 点已在原生竖屏测试界面验证（四角对齐，矩阵可保持为空）；桌面横屏旋转
  仍需 rootfs/KWin 验证；
- 用 `TOUCHTEST` 原始坐标：四角、中心、10 点同时按；记录 min/max 与方向（已完成）；
- **手写笔暂缓**：当前无笔，笔镜像
  `_build/elish-m3-pmos/boot-touch-test-v9-pmos-pen/boot-ktz-touch-test-v9-pmos-pen.img`
  保留，等有笔时再验证 hover/压力/倾斜/按键；
- 判断是否需要 `novatek,swap-xy` / 翻转；确认 `ABS_MT_POSITION_X/Y` 范围；
- 笔：hover、压力、倾斜、`BTN_STYLUS/BTN_STYLUS2`；pmOS wiki 说笔工作，侧键走蓝牙，
  所以 `BTN_STYLUS*` 可能只对部分笔/应用有意义；
- 把结果写入 `system_files/usr/lib/armada/devices/xiaomi-elish.conf` 的
  `ARMADA_DESKTOP_TOUCHSCREEN_CALIBRATION`（WIP 中仍为空），并扩展
  `tests/desktop-touchscreen-test.sh` 的断言；
- 桌面层仍需 rootfs；没有 rootfs 时只能验证 evdev 与矩阵数学。

### P3：电源管理（跳过，2026-11-04 决定暂不做）

> 暂不验证；pmOS 驱动已有 panel follower 和 resume 重下载固件逻辑，后续需要时再做。

- 屏幕 off/on、s2idle：pmOS 驱动有 panel follower 和 resume 重下载固件；
- 检查 IRQ wake、无 IRQ storm；必要时把 `ts_sleep` pinctrl 引入。

### P4：kShimC runtime 触屏（跳过，2026-11-04 决定暂不做）

> 暂不做。no-flash 控制器在冷启动菜单阶段没有可运行固件，runtime 触摸需要单独解决
> 固件来源；M3 的 Linux 触摸不依赖它。

- 在 `kshim-success-source` 新增 `src/drivers/novatek_spi.c`（协议/报文解析），
  复用 `CrQupInit`/`CrGeniSpiTransfer` 和 `kshim_touch_update()` 的旋转/多点逻辑；
- `src/dt/touch.c` 增加 `novatek,NVT-ts-spi` 资源解析（QUP SPI、GPIO39、无 reset）；
- `platform.c` 的 `start_touch()` 按 `r->touch.generation` 分派；
- `elish_defconfig` 打开 `CONFIG_KSHIM_TOUCH`；失败必须回退音量/电源键；
- runtime **不做 host-download**（4 MiB 槽内没有固件空间），依赖 IC 已被 Linux 下载过？
  这点需要重新评估：no-flash 控制器在冷启动进入 kShimC 时没有固件，runtime 触摸可能
  必须自带固件或先由 bootloader/Linux 侧加载。建议把 runtime 触摸放到最后，并先确认
  菜单阶段控制器是否已有可运行固件（可能需要 runtime 内置精简固件或放弃菜单触摸）。

## 6. 仓库与流程事项

1. **分支（已做）**：`feat/elish-m3` 已从 rebase 结果创建（基于 `a5d0113`，HEAD
   `dc39dde`）；`wip/elish-m3` 保留原样作为历史。后续改动在 `feat/elish-m3` 上继续。
   rebase 的关键处理：`M3-PLAN.md` 以 `port/elish` 版本为准（WIP 的重复提交被跳过）；
   `device-env` 与 `desktop-touchscreen-test.sh` 采用 TB710FU + elish 的并集；
   `0224`/`0225` 改号为 `0760`/`0761` 并追加在 TB710FU 段之后。
2. **测试 init 的 kmsg dump**：v9 使用的 `init-touch-test.c` 是在 WIP 版本上临时加的
   8 秒 kmsg 过滤输出，尚未提交；本地副本在
   `_build/elish-m3/tools/init-touch-test-v9.c`。若采用，应把这段提交到
   `feat/elish-m3`，并给 `build_min_initramfs.py` 增加正式的 `--firmware SRC:DEST`
   （可重复）选项；本次的 `_build/elish-m3/tools/build_initrd_fw.py` 只是本地实验脚本。
3. **固件分发**：以 TB710FU 为范例，**不把 proprietary 触摸固件提交到仓库**，
   在设备 README 的“固件”节提供从本机 Android `/vendor/firmware/` 提取的说明；
   pmOS 固件仓库只用于本地验证。若将来确认许可允许入库，建议路径
   `system_files/usr/lib/firmware/novatek/nt36523-{csot,boe}.bin`，DTS 同步改为
   `novatek/nt36523-csot.bin`（与 pmOS 一致），避免再维护
   `novatek_nt36523_k81a_fw02.bin` 别名。
4. **内核重建**：任何 DTS/驱动/配置改动后必须全量重编内核（`FAST=1` 有已知 config
   merge 问题，见 README）；只改 initramfs 时可直接复用现有 `Image`/DTB 重打包。
5. **测试**：扩展 `devices/xiaomi-elish/tests/test_m2_initramfs.py` 断言固件条目与大小；
   `tests/desktop-touchscreen-test.sh` 目前只断言 profile，校准矩阵填入后补断言；
   host 侧可为触摸 init 的坐标映射加一个纯数学测试。
6. **文档**：P0 有结果后更新 README 功能表（触屏/笔状态）、M3-PLAN 的固件假设
   （2.3 节）和收束记录；把“固件可选”改成“no-flash，必须 host-download”。

## 7. 待决问题

1. 固件按 TB710FU 的模式不随仓库分发；M6 安装流程如何提示用户从
   `/vendor/firmware/novatek*` 提取，并在缺失时给出可诊断的提示？
2. 采用“先修 `nt36536`”、“复用上游 `nt36532`”还是“引入 pmOS `nt36523` 驱动”？
   前者改动小但可能继续踩 vendor 驱动的坑；中者已在统一内核且有 NT36523 chip 表，
   但硬编码 TB710FU 固件名、模块化；后者是已知工作的实现，但多一份驱动、需要
   兼容性隔离。
3. CSOT/BOE 与 `nt36523-csot.bin`/`nt36523-boe.bin` 的对应关系是否需要按
   `display-maker`（0x42/0x08/0x35）再细分？pmOS 只按面板分两个文件。
4. kShimC runtime 触摸在 no-flash 控制器上的固件来源（见 P4）。
5. 桌面层验证路径：等 M6 安装流程，还是 M4 的临时 USB/外置 rootfs（需先验证 elish USB-C host）。
6. **手写笔待验证**：pmOS `nt36523` 驱动和笔 DTB 已就绪，笔镜像（M4.3）
   `_build/elish-m3-pmos/boot-touch-test-v9-pmos-pen/` 保留；当前无笔，等硬件到位后验证
   hover、压感、倾斜和侧键。

## 8. 参考

- [设备 README](../README.md)
- [M3-PLAN.md](M3-PLAN.md)
- postmarketOS wiki：<https://wiki.postmarketos.org/wiki/Xiaomi_Mi_Pad_5_Pro_(xiaomi-elish)>
  （重定向到 wiki.nura.eco；Touchscreen / Stylus = Works）
- 固件包：<https://pkgs.postmarketos.org/package/v25.12/postmarketos/aarch64/firmware-xiaomi-elish-touchscreen>
- 固件仓库：<https://github.com/lujianhua/xiaomi-elish-firmware>（commit `51e9ac8…`）
- pmOS 内核（含 `nt36523` 驱动与 elish DTS）：
  <https://gitlab.postmarketos.org/soc/qualcomm-sm8250/linux>，tag
  `sm8250-7.2.0_git20261010`
- enuma 上游补丁系列（说明 touch 尚未 upstream）：
  <https://lore.kernel.org/linux-arm-msm/20260730-sm8250-xiaomi-enuma-v1-0-ed6d8fb99668@dawidwrobel.com/T/>
- 2026-11-04 的上游合并：merge `a5d0113`（`port/elish`），53 个上游提交；相关新增为
  TB710FU 的 `0720`–`0722` NT36532 触摸驱动、`KERNEL_OVERLAYS` 机制和 TB710FU 固件策略。
- 上游 NT36532 驱动：[0720](../../../packages/kernel/patches/0720-input-touchscreen-add-nt36532-spi.patch)、
  [0721](../../../packages/kernel/patches/0721-input-nt36532-scan-for-the-pen-by-default.patch)、
  [0722](../../../packages/kernel/patches/0722-input-nt36532-parent-the-input-devices-to-the-SPI-device.patch)
- [TB710FU README 的固件节](../../lenovo-tb710fu/README.md#固件)（proprietary 固件从本机提取的范例）
