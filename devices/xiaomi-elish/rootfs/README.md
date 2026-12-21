# elish 正式 rootfs 构建流程

> 目标机型：Xiaomi Pad 5 Pro（elish，SM8250，CSOT 面板）
> 状态：**rootfs 树与 boot capsule 已可复现产出**；正式 initramfs 仍需 ARM64 容器，
> DSP remoteproc 固件仍是上游通用版。详见 §6、§7。

这一套脚本替代了 M4.2 的临时做法（上游 OCI 镜像解包 + 手工叠加 + USB 引导），
产出形态对齐 Y700 Gen5（TB323FU）的安装流程：

* 一棵**干净的 ext4 root 树**（去掉临时用户数据、换上本机内核模块、装好
  profile / 固件 / 主机名 / 分区标签 / 朝向 / 时区 / BLS 条目）；
* 一份 **boot capsule**（kernel + initrd + DTB + BLS 条目），供
  `system_files/usr/libexec/armada/kshim-build-boot.py --layout installed` 消费。

参考实现（风格与步骤的基准）：

* `devices/lenovo-tb323fu/kernel/tb323fu-linux-11a25bf8/tb323fu-linux-11a25bf89b65fff48112a91a0b25bc247e7736d8/rootfs/armada/build-rootfs.sh`
* 同目录 `tools/install/install.sh` + `tools/install/distros/armada.sh`

---

## 1. 快速开始

```sh
cd <repo>/devices/xiaomi-elish/rootfs

# 1) 构建 root 树 + boot capsule
sh build-rootfs.sh

# 2) 生成正式 initramfs（自制 init，不需要 ARM64 容器）
python3 build-initramfs.py --out <build>/rootfs/initramfs-official-v1.cpio.gz

# 3) 把 initramfs 放进 capsule 并更新校验和
sh build-rootfs.sh --initrd <build>/rootfs/initramfs-official-v1.cpio.gz
```

> USB 引导形态需要额外打包 USB 模块：`python3 build-initramfs.py --usb --out ...`。

默认路径（相对本仓库的构建目录 `_build/`）：

| 东西 | 路径 |
| --- | --- |
| 输入：已解包的 OCI 根 | `_build/elish-m4/rootfs/armada-testing-rootfs/rootfs`（**只读**） |
| 输入：合并后的内核模块 | `_build/elish-m4/kernel-merged/lib/modules/7.2.6` |
| 输入：原厂 GPU 固件 | `_build/elish-m4/rootfs/fw-stage/` |
| 输入：DSP remoteproc 固件 | `_build/elish-m4/rootfs/fw-dsp/` |
| 输出：干净的 root 树 | `_build/elish-m4/rootfs/elish-rootfs-clean/` |
| 输出：boot capsule | `_build/elish-m4/rootfs/capsule/` |

`build-rootfs.sh --help` 列出全部选项。脚本**可重复执行**：再跑一次会用
`rsync --delete` 把目录树恢复到同样的确定状态。

> 属主：上游 OCI 镜像在非 root 下解包时属主已被压平成构建者本人，脚本改不回
> `root:root`。脚本在 root（或 `fakeroot`）下会自己修正；否则会打印需要以 root
> 执行的 `chown` 命令。详见 §7。

---

## 2. 输入清单

| 输入 | 必需 | 默认位置 | 说明 |
| --- | --- | --- | --- |
| OCI 根目录 | 是（`RELEASE=` 分支除外） | `_build/elish-m4/rootfs/armada-testing-rootfs/rootfs` | 上游 `ghcr.io/armada-os/armada:testing` 解包后的 rootfs 层（约 14 GB）。**只读使用，脚本不会改它** |
| 内核模块 | 是 | `_build/elish-m4/kernel-merged/lib/modules/7.2.6` | 合并后的统一内核模块（含 `extra/aw882xx`、`extra/als-bridge`）与 `vmlinuz`、elish DTB |
| 触摸固件 | 建议 | `<source>/usr/lib/firmware/novatek/` | `novatek_nt36523_k81a_fw01.bin`、`fw02.bin`（DTB 用 `firmware-name` 请求 `fw02.bin`） |
| 原厂 GPU 固件 | 建议 | `_build/elish-m4/rootfs/fw-stage/` | `qcom/sm8250/xiaomi/elish/a650_zap.mbn` + `.b00/.b01/.b02`（原厂分段）、`qcom/a650_gmu.bin`、`qcom/a650_sqe.fw` |
| DSP remoteproc 固件 | 占位 | `_build/elish-m4/rootfs/fw-dsp/` | `qcom/sm8250/xiaomi/elish/{adsp,cdsp,slpi}.mbn`（上游通用版，**临时方案**） |
| 正式 initramfs | 否 | — | 用 `build-initramfs.py` 在本机生成（自制 init，见 §6） |
| 仓库内的 profile | 是 | `<repo>/system_files/usr/libexec/armada/device-env`、`.../devices/xiaomi-elish.conf` | 从仓库复制进 root 树，保证与仓库同步 |

### GPU 固件为什么是"混"的

| 文件 | 来源 | 原因 |
| --- | --- | --- |
| `qcom/sm8250/xiaomi/elish/a650_zap.mbn` + `.b00/.b01/.b02` | **原厂** | elish 的 DTB 请求的就是这个厂商路径；`mdt_loader` 用固件名最后三个字符推导分段名，缺一段就 `gpu hw init failed: -110` |
| `qcom/a650_sqe.fw` | 上游 linux-firmware | 原厂 SQE ucode 是 `0x93`，内核要求 `>= 0x95`（`a6xx_ucode_check_version`）；上游这版是 `0x112` |
| `qcom/a650_gmu.bin` | 上游 linux-firmware | 与 SQE 同版本配套 |

`fw-stage/` 里的 `a650_sqe.fw` / `a650_gmu.bin` 就是上游 linux-firmware 的那两份
（sha256 与镜像里 `qcom/a650_sqe.fw.xz` 解压后一致），只有 zap MDT 是原厂的。

---

## 3. 产物目录结构

### 3.1 干净的 root 树 `_build/elish-m4/rootfs/elish-rootfs-clean/`

```
elish-rootfs-clean/
├── .armada-elish-rootfs          # 本脚本产出的标记（rsync --delete 会保护它）
├── boot/loader/entries/
│   └── elish-armada.conf         # BLS 条目
├── etc/
│   ├── fstab                     # PARTLABEL=elish-armada / ext4
│   ├── hostname                  # elish-armada
│   ├── hosts
│   ├── localtime -> ../usr/share/zoneinfo/Asia/Shanghai
│   ├── machine-id                # 空（首次启动由 systemd 生成）
│   ├── modules-load.d/           # 裁剪后的清单（见 §4 步骤 3b）
│   ├── gamescope-session-plus/sessions.d/steam   # ORIENTATION=right
│   └── systemd/system/           # bootc / ostree 的服务被 mask 成 /dev/null
├── usr/lib/
│   ├── modules/7.2.6/            # 合并后的内核模块 + vmlinuz + dtb/
│   ├── firmware/
│   │   ├── novatek/              # 触摸固件
│   │   └── qcom/
│   │       ├── a650_gmu.bin, a650_sqe.fw
│   │       └── sm8250/xiaomi/elish/
│   │           ├── a650_zap.mbn + .b00/.b01/.b02   # 原厂 GPU
│   │           ├── adsp.mbn, cdsp.mbn, slpi.mbn   # 上游通用版（临时）
│   │           └── README.elish-firmware
│   ├── lib/armada/devices/xiaomi-elish.conf   # elish profile
│   └── …
├── usr/libexec/armada/device-env              # 机型识别（仓库副本）
└── var/home/armada/                           # 干净的 armada 家目录（uid 1000）
    ├── .bashrc .bash_profile .bash_logout
    └── Desktop/
```

### 3.2 boot capsule `_build/elish-m4/rootfs/capsule/`

```
capsule/
├── boot/                                # BOOT 分区（ext4，label=boot）的内容
│   ├── Image                            # kernel（= modules/7.2.6/vmlinuz）
│   ├── initramfs.img                    # initrd（自制 init，见 §6）
│   ├── dtb/qcom/
│   │   ├── sm8250-xiaomi-elish-csot.dtb  # CSOT 面板（本机在用）
│   │   └── sm8250-xiaomi-elish-boe.dtb   # BOE 面板（备用）
│   └── loader/entries/elish-armada.conf  # BLS 条目
├── installer-result.template.json       # 安装器结果模板（见 §5）
├── capsule-status.json                  # 哪些验证过、哪些是占位
├── SHA256SUMS                           # 全部文件的 sha256
└── INITRAMFS-HOWTO.md                   # dracut 备选路线的说明
```

`kshim-build-boot.py --layout installed` 需要四类输入，本 capsule 逐一对应：

| 消费方要的 | capsule 里的 | 备注 |
| --- | --- | --- |
| kernel image | `boot/Image` | ARM64 Image，`ARM\x64` magic @0x38 |
| initrd | `boot/initramfs.img` | 自制 init，本机生成，见 §6 |
| BLS 条目文件 | `boot/loader/entries/elish-armada.conf` | |
| DTB 目录（fdtdir） | `boot/dtb/` | 里面是 `qcom/sm8250-xiaomi-elish-csot.dtb` |
| `installer-result.json` | `installer-result.template.json` | 真身由 `armada-installer` 装机时写到 `<BOOT>/installer-result.json`；消费方读的是那一份 |

---

## 4. `build-rootfs.sh` 分阶段做了什么

括号里是对照的**上游 TB323FU 配方**（`rootfs/armada/build-rootfs.sh`）的步骤。

| 阶段 | 做什么 | 与上游的差别 |
| --- | --- | --- |
| 0 | 准备输出目录；只允许覆盖带标记的目录 | 上游直接写挂载点 |
| 1 | rsync 整棵 OCI 根；排除 `/ostree`、`/sysroot`、`/packages`（bootc 部署残留）与 `/var/home/armada/.[a-z]*`（Steam / 3.3 GB 游戏 / Firefox profile / flatpak 用户状态） | 上游是从 release 镜像的 btrfs 里取 OSTree 部署 + `/var`；这里改为直接用已解包的 OCI 根 |
| 2 | 清临时用户数据，留 `armada`（uid 1000）家目录骨架（`.bashrc` 等 + 空 `Desktop/`），`/var/roothome` 700 | 同上游 |
| 3 | 用合并后的 `7.2.6` 模块整体替换 `/usr/lib/modules` | 同上游（上游是 `MODULES_FROM`） |
| 3b | **裁剪 `modules-load.d`**：逐个模块用 `modinfo -b <root> -k 7.2.6` 查这个内核有没有；没有的写进 `/etc/modules-load.d/<name>.conf` 并把 `/usr/lib/modules-load.d/<name>.conf` 里的对应行注释掉 | 上游是在 chroot 里 `modprobe -n -q -S`；这里不用 chroot（本机跑不了 arm64 用户态），改用 `modinfo` |
| 4 | 拷贝固件：novatek（触摸）、qcom GPU（原厂 zap 分段 + 上游 GMU/SQE）、DSP remoteproc（上游通用版，标注为临时） | 上游拷 `qcom/ ath12k/ qca/ novatek/` 四个目录 + `aw882xx_acf.bin` |
| 5 | 装 elish profile（`device-env` + `xiaomi-elish.conf` + `defaults.conf`）、主机名 `elish-armada`、`/etc/hosts`、fstab（`PARTLABEL=elish-armada`）、时区、Gaming Mode 朝向 `right` | 上游写的是 `tb323fu-armada` 与自己的朝向矩阵 |
| 5b | mask 掉 bootc / ostree / modem 相关的 systemd 服务（这棵 root **不是** OSTree 部署） | 与上游同一份清单 |
| 5c | 可选 `DEV_ACCESS=1`：usb0 网卡、ttyGS0 上 root 自动登录、sshd 允许 root | 同上游 |
| 6 | 生成 BLS 条目 `boot/loader/entries/elish-armada.conf` | 上游没有这一步（BLS 由安装器写） |
| 7 | 属主：root / fakeroot 下修正为 `root:root`（`/var/home/armada` 保持 1000:1000）；非 root 时打印 `chown` 命令 | 上游在挂载点上做，天然是 root |
| 8 | 生成 boot capsule（kernel / DTB / initrd / BLS / SHA256SUMS / 状态文件） | 上游没有这一步 |

### 朝向说明

elish 的面板**物理上是 1600×2560 竖直**（DTB 里 `panel@0` 的 `rotation = <0x5a>`，
即 90°），桌面跑的是 2560×1600 横屏。所以：

* `ARMADA_PANEL_ORIENTATION=right`（仓库里 `xiaomi-elish.conf` 已经是这个值）；
* `ARMADA_GAMESCOPE_USE_ROTATION_SHADER=1`（DPU 内联旋转器吃不下这个面板尺寸，
  用 shader 旋转画面）；
* Gaming Mode 的 `ORIENTATION=right`（`/etc/gamescope-session-plus/sessions.d/steam`）；
* **触摸校准矩阵暂不写死**：`xiaomi-elish.conf` 里的
  `ARMADA_DESKTOP_TOUCHSCREEN_CALIBRATION` 目前是空的（M4.2 还没给结论），
  脚本只在它非空时才生成 `99-elish-touch-gamescope.rules`。

---

## 5. 装机侧怎么用这份 capsule

`armada-installer` 的磁盘布局（常量在 `system_files/usr/libexec/armada/armada-installer`）：
ESP 512 MiB、BOOT 1 GiB、ROOT ≥ 32 GiB、Android ≥ 8 GiB；ROOT 是 btrfs + OSTree
部署（`root`/`var`/`home` 三个 subvolume），BOOT 是 ext4（label `boot`）。

1. 装机：把这份 root 树和 capsule 交给安装器/安装流程；
2. 安装器写出 `installer-result.json`（`deployment_checksum`、`filesystem_uuids.boot`、
   `filesystem_uuids.root`、`bls`、`image`、`initrd`、`fdtdir`、`options`），
   并把 BLS 改写成 `root=UUID=… boot=UUID=… ostree=…`；
3. 打包：
   ```sh
   python3 system_files/usr/libexec/armada/kshim-build-boot.py \
       --layout installed \
       --board ELISH \
       --raw-profile xbl-evidence \
       --installer-result <BOOT>/installer-result.json \
       --boot-dir <挂载的 BOOT 分区> \
       --stock-boot <原厂 boot.img> --runtime <kShimC.bin> \
       --packer <MBKP> --unpacker <UnpackTool> \
       --avbtool packages/kshim-tools/vendor/avbtool.py \
       --out <输出目录>
   ```

   > `--repacker` 现在可以省略：打包器按 `--board` 自动选对应 boot 头格式的
   > repacker（TB322FC → v4，ELISH → v3）。显式传入仍然有效。
   >
   > `--raw-profile xbl-evidence` 用 elish 的 192 MiB 证据预算；packed kernel
   > 超过保守的 128 MiB 上限，不给这个开关会在 `raw:size<=loader-budget` 停下。
   > **该预算来自 elish XBL 的内存预留推断，不是实测 loader 上限。**

### 消费方的机型参数化（已解决）

打包器原先把机型写死成 Elden（`INSTALLED_ELDEN_DT_REL`、
`REQUIRED_COMPATIBLE`）。现在改成了 `--board` 参数化：

| profile | required compatible | DTB 路径 | boot 头 | repacker |
| --- | --- | --- | --- | --- |
| `TB322FC`（默认） | `lenovo,elden` + `qcom,sm8750` | `qcom/sm8750-lenovo-elden.dtb` | v4 / 1584 | `repack_boot_v4.py` |
| `ELISH` | `xiaomi,elish` + `qcom,sm8250` | `qcom/sm8250-xiaomi-elish-csot.dtb` | v3 / 1580 | `repack_boot_v3.py` |

ELISH profile 还带上几处 elish 特有的事实：

* `boot_size` 是 128 MiB（原厂 `boot.img` 恰好 134217728 字节），不是 96 MiB；
* v3 头要**保留原厂 ramdisk**，所以 `ramdisk_size` 的检查与 AVB
  `original_image_size` 的算法都跟 v4 不同；
* Linux Image 的 `text_offset` 要**重定位**成原厂的值（0x80000 vs 主线的 0x0），
  否则 packer 无法把它放到 2 MiB 边界——这是 v3 驱动早就处理过的细节；
* 打包器会先校验 ext4 之类的设备树指纹，避免把别的机型的 DTB 打进来。

**实测**：ELISH 的 installed 布局离线验证通过，404 项检查全过，产出
`boot.img` 134217728 字节（sha256 `7b07b4cfb6564315a058a352b585c527a58ccbd027b1f2e28aa8732664731bc1`）。
TB322FC 的默认路径做了逐字节回归：改动前后 `boot.img` / `PackedKernel` /
`PackedKernel.gz` 的 sha256 完全相同，240 项检查的序列也一模一样。

> ⚠️ 上面这些都是**离线字节级校验**，不等于实机可用。

另外：`elish` 已经进入 kShimC 的 `device_board_has_disk_boot()` 列表，
磁盘引导打开了（M6）。但 elish 的 SM8250 UFS/SMMU 实机参数还没测，
`native_board()` 仍然**不含** ELISH——实测之前不放行原生 UFS 路径。

---

## 6. initramfs：自制 init 方案（已落地）

**状态：正式 initramfs 已生成并通过离线验证。**
`capsule/boot/initramfs.img` = `initramfs-official-v1.cpio.gz`，262024 字节。

### 为什么不用 dracut

合并后的 elish 7.2.6 内核里，UFS 主机驱动（`ufs-qcom` / `ufshcd-core`）和 ext4
都是**内建**的（见 `lib/modules/7.2.6/modules.builtin`），elish 的设备树也有 UFS
主机节点 `ufshc@1d84000`（compatible `qcom,sm8250-ufshc`）与
`qcom,sm8250-qmp-ufs-phy`。

也就是说，从内部 UFS 引导时 initramfs **不需要加载任何存储模块**就能认出 rootfs
分区——这正是 dracut 在这里能提供的主要价值。剩下的只是一次挂载 + 一次
switch_root，自制 init 更小、更可控，也不需要 ARM64 容器。

### 生成方式

```sh
python3 build-initramfs.py --out <输出路径>
```

它做三件事：

1. 用 `aarch64-linux-gnu-gcc` 静态编译 `init-rootfs.c`；
2. 打包成 newc 格式 cpio（固定 mtime 的 gzip，同样的输入产出同样的字节）；
3. 校验体积不超过 12 MiB。

产物里只有：一个静态 aarch64 `init`，以及 `dev` / `proc` / `sys` / `run` /
`etc` / `newroot` 目录和几个设备节点。**不打包任何内核模块**（正式路径不需要；
UFS/ext4 已内建）。

### init 的 rootfs 定位顺序

1. **内核命令行的 `root=`**（正式安装路径）：支持 `PARTLABEL=`、`UUID=`、
   `LABEL=` 和直接设备路径。安装器写 bootloader 的 BLS options 形如
   `root=PARTLABEL=elish-armada`。
2. **兜底按 ext4 label 扫全盘分区**（USB 引导路径）：匹配 `elish-root`。

`PARTLABEL=` 走 `/sys/class/block/<part>/uevent` 的 `PARTLABEL=` 字段；
`UUID=` 直接读 ext4 超级块里的 filesystem UUID；`LABEL=` 读 ext4 label。

挂载前会先校验 ext4 超级块魔数，避免挂错分区——M4.2 踩过内部 UFS 与 USB 盘
都叫 `sd*` 的坑。

### USB 引导形态仍然可用

加 `elish.usb=1` 会在启动时额外加载 USB PHY/dwc3 模块（USB 引导要靠它们枚举
U 盘），并把 USB 模块打进 initramfs：

```sh
python3 build-initramfs.py --usb --out <输出路径>
```

elish 的 `usb@a6f8800` 用的是旧的 `qcom,dwc3` 绑定，HS PHY 匹配
`qcom,usb-snps-hs-7nm-phy`（snps-femto-v2），不是 qusb2。这两个模块名是 M4.2
实机调试出来的。

### switch_root 的顺序

`bind mount /dev /proc /sys` → `chdir(/newroot)` → `chroot(".")` → `exec /sbin/init`。
顺序不能换：早先用 `MS_MOVE` 搬挂载点，initramfs 里没有对应目录，必然失败。

### 离线验证

| 检查 | 结果 |
| --- | --- |
| cpio newc 解包 | 通过：`init` 是 aarch64 静态可执行，目录齐备 |
| QEMU 冒烟 | 通过：`qemu-system-aarch64 -M virt -cpu cortex-a53` 启动，日志前缀 `ARMADA-ROOTFS:`，进入等待 rootfs 的循环 |
| capsule 自校验 | 通过：`SHA256SUMS` 全部匹配 |

> QEMU 的 `virt` 机器没有真实块设备，所以日志里 `block devices=0` 是预期的；
> 它验证的是 init 自身能启动并进入定位循环，不是 rootfs 挂载。

### dracut 路线保留（后续可选升级）

`build-initramfs.sh` 仍然完整保留了「在 ARM64 容器里跑 dracut」的流程。它的价值
在将来改用 **btrfs + OSTree 部署**时体现（ostree 支持、自带的 systemd/udev
工具链、armada-splash），届时应切换过去。在当前的 ext4 + 普通 root 形态下，
自制 init 是更好的选择。

dracut 路线的已知阻塞（本机实测）：

| 检查 | 结果 |
| --- | --- |
| `podman` rootless | 起不来：`/run/user/1000` 只读 → `newuidmap: Could not set caps` |
| `/proc/sys/fs/binfmt_misc` | 没挂载，也没有权限挂载 → `qemu-aarch64` 没注册成 binfmt |
| 宿主机的 `dracut` | 能跑，但没有 ostree 模块，而且生成出来是 x86 的东西 |
| 上游镜像里的 `usr/lib/modules/7.2.6/initramfs.img` | **不能用**：那是 x86 构建机上的 early-microcode cpio（sha256 `7d0e5547…`），内容只有 AMD 微码 |

## 7. 仍是占位 / 未验证的部分

| # | 项目 | 状态 | 归属 |
| --- | --- | --- | --- |
| 1 | 正式 initramfs | **已落地**：自制 init，`initramfs-official-v1.cpio.gz`（262024 字节），cpio 解包与 QEMU 冒烟均通过 | §6 |
| 2 | DSP remoteproc 固件 | **临时方案**：装的是上游通用版 `adsp/cdsp/slpi.mbn`，没有厂商签名，remoteproc 可能拒绝加载（音频/传感器不可用） | M5 |
| 3 | `venus.mbn` | **缺来源**：elish 的 DTB 还请求 `qcom/sm8250/xiaomi/elish/venus.mbn`，`fw-dsp/` 里没有 | M5 |
| 4 | root 树的属主 | 非 root 构建时全是构建者本人；脚本打印了 `chown` 命令，但没自动改 | §1 |
| 5 | `kshim-build-boot.py` 的 Elden 硬编码 | **已解决**：打包器改成 `--board` 参数化（TB322FC / ELISH），TB322FC 路径逐字节零变化 | M6 |
| 6 | kShimC 磁盘引导 | **已打开**：`device_board_has_disk_boot()` 接受 elish，manifest 接受 board id 4 | M6 |
| 7 | `build_files/edl-devices.json` | 没有 elish 条目（镜像构建路径的机型表） | 后续 |
| 8 | RELEASE 分支 | 代码已实现（下载 → sha256 → btrfs → OSTree 部署 → 拷成普通 root），**本次没有真的下载 6 GB 镜像，因此未验证** | §8 |
| 9 | 实机验证 | 整套流程**没有在真机上跑过** | M6 |
| 10 | boot.img 容量 | packed kernel 137429452 字节 > 保守的 128 MiB 上限；需 `--raw-profile xbl-evidence`（192 MiB 证据预算，**非实测 loader 上限**）才能打包 | M6 |

---

## 8. RELEASE 分支（上游 release 磁盘镜像）

上游 TB323FU 的配方是从 release 磁盘镜像里取根分区（btrfs + OSTree 部署），
再拷成普通 ext4 root。这个分支照搬了那套逻辑：

```sh
RELEASE=20260926 \
IMAGE_SHA256=2213cc709bca39c977f7d0810150810436f82115df2e13275b0557fd571a3c7a \
WORK_DIR=/var/tmp/armada \
sh build-rootfs.sh
```

流程：下载 `https://downloads.armadaos.dev/release/armada-$RELEASE.img.gz`
（sha256 校验）→ 解压 → `losetup` 挂 btrfs → 找到唯一的 OSTree 部署 →
rsync 部署 + `/var` 成普通 root。

**需要 root**（`losetup` + 挂 btrfs），会下载约 6 GB，本仓库不预置。
本次任务没有跑过这条路径。

---

## 9. 目录里的两个脚本

| 文件 | 作用 |
| --- | --- |
| `build-rootfs.sh` | 主脚本：干净的 root 树 + boot capsule |
| `build-initramfs.py` | **正式 initramfs**：编译自制 init 并打包 cpio（当前用的就是这个） |
| `init-rootfs.c` | initramfs 里的 init：按 `root=` 定位 rootfs，然后 switch_root |
| `build-initramfs.sh` | 备选路线：在 ARM64 容器里用 dracut 生成（将来的 btrfs + OSTree 部署才需要） |
