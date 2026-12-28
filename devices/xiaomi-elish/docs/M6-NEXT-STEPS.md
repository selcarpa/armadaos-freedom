# elish M6 阶段 1–2 完成记录（含下一阶段计划）

> 记录 M6 阶段 1（模型能力表 + kShim 磁盘引导）与阶段 2（正式 rootfs 与固件包）
> 的落地内容、验证证据，以及阶段 3 的计划与遗留项。
>
> 提交：`0e7090b4 feat(elish): M6 阶段 1-2：模型登记、磁盘引导、正式 initramfs 与机型参数化打包`
> 分支：`feat/elish-m4`（已推送到 `origin/feat/elish-m4`）

## 0. 结论先行

- **M6 阶段 1、2 已完成并落库**。elish 已经是能力表里的第四个注册机型，
  kShim 的磁盘引导路径对它打开，正式 initramfs 与正式 boot 打包产物都在。
- **全部证据都是离线的**。没有在 elish 真机上跑过任何一条装机链路。
  404 项 boot 离线检查、952 项 Python 测试、86 项 kShim host 测试证明的
  是「构建产物自洽」，**不是**「设备能用」。
- **本阶段挖出的最重要事实**：elish 原厂 boot 是 **v3 header（1580 字节）**，
  而仓库里既有的打包器只处理 **v4（1584 字节）**。这不是一个参数差异，
  而是三处打包语义都不同（ramdisk 保留、`text_offset` 重定位、boot 分区大小）。
  v3 路线在 `devices/xiaomi-elish/boot/build_linux_boot_v3.py` 里早就存在，
  本阶段做的是把 v4 驱动参数化，让它能同时走两条路线。
- **下一阶段（阶段 3）的前置是安装器**。`armada-installer` 的分区模型假定
  单设备、512 字节扇区、且在 `userdata` 之后划区；而 elish 内部 UFS 有 6 个
  LUN、扇区 4096 字节。不改安装器，ARMADA_BOOT 磁盘安装这条路线走不通。
  （**2026-12-22 更正**：阶段 1–2 记的「elish 没有 `userdata`」是错的——
  `userdata` 在 LUN 0 末位且 grow-to-fill。见 §4。）

### 0.1 本阶段修复的两个「假绿」问题

1. **kShim 测试自身的缺陷**：`tests/boot_disk_manifest_test.c` 的
   `test_structural_rejections()` 把 `key[0]` 改成 0x02 之后**没有恢复**。
   后续断言（期望 11/12/13）实际全部撞在更早的公钥检查（返回 10）上——
   测试是绿的，却没测到它声称要测的东西。补了 `memcpy` 恢复后 86/86 通过。
2. **fixture 真实性**：用 `cryptography` 独立验证
   `armada_fixture_signature` 是**真实有效的 ECDSA-P256 over SHA256(manifest)**，
   且篡改 manifest 一个字节会被正确拒绝。（第一次脚本用错了 API 造成双重
   哈希，修正后才通过。）

## 1. 已落地的代码

### 1.1 模型能力表（阶段 1）

`system_files/usr/lib/armada/updates/models.py`：

| 字段 | 值 |
| --- | --- |
| `board_id` | 4 |
| `compatible` | `xiaomi,elish` |
| `soc_compatible` | `qcom,sm8250` |
| `disk_boot` / `offline_upgrade` | True / True |
| `mirrored_boot` / `gbl_envelope` | False / False |

新增常量：

```python
WITHOUT_EDL_CHANNEL_MODELS = frozenset({"ELISH"})
```

**为什么单独列一个集合**：elish 进不了 9008，形态上不适用 EDL profile，
补了也不会被用到，反而会让人以为有一条救砖路。相关断言改成**精确不变量**
（「恰好这些机型没有 EDL 通道」）而不是「这些机型没有」——否则再加一个
机型时旧的宽松断言会静默通过。

`build_files/` 下五处机型表同步了 ELISH（`build-edl-package.sh`、
`build-edl-runtime.sh`、`make-edl-raw-package.py`、`armada_boot_install.py`、
`boot-disk-manifest.py`），它们都写着「Keep this list in sync with
models.py」。`build_files/edl-devices.json` **不含** elish——那是 EDL
设备登记表，elish 本来就不该出现。

### 1.2 kShim 磁盘引导（阶段 1）

| 文件 | 改动 |
| --- | --- |
| `src/include/device_info.h` | 4 个 `_Static_assert` 锁死 board id 映射；`device_board_has_disk_boot()` 接受 ELISH |
| `src/core/boot_disk_manifest.c` | manifest 白名单接受 board id 4 |
| `src/core/boot_disk_load.c` | ARMADA_BOOT 与 recovery 两张路径表加 ELISH |
| `src/core/boot_settings.c` | 检测到 elish 时不被 Y700 手动选择改名 |
| `src/core/storage_config.c` | board id 4 纳入诊断记录去重 |
| `src/core/storage_settings.c` | board id 4 纳入诊断→Linux 转换 |
| `src/core/boot_disk_binding.c` | board 4 纳入诊断条目的 verbose 参数处理 |
| `src/arch/arm64/storage_settings_native.c` | `native_board()` **仍不含** ELISH（见下） |

**`native_board()` 为什么不放行 elish**：elish 的 SM8250 UFS/SMMU profile
没有实测。`storage_probe_collect()` 仍然拒绝这块板
（`STORAGE_PROBE_BOARD_UNSUPPORTED`），`storage_ufs_dma.c` 的解码器只认识
实测过的 SM8750 / SM8850 / SM8650 寄存器窗口。列进 `native_board()` 只会让
预检继续以 `KSHIM_UFS_UNSUPPORTED` 失败，而把板子列进采集器则会去读从未
验证过的寄存器。代码里写了完整的**解冻条件**：实测 SM8250（Kona）的
UFS/SMMU 入口状态，核对寄存器窗口与 SMMU 流布局，然后同时改
`storage_probe_collect()`、`storage_probe_native_capture()`、
`kshim_ufs_dma_is_identity()` 和 `native_board()`。

**顺手修的一个命名误导**：`kshim_token_board2_diag_filtered()` 的语义其实
与机型无关（滤掉 `quiet` / `loglevel=*` / `rd.break*`），只是名字带着
board2。既然 board 4 也共用，改名为 `kshim_token_diag_filtered()`。

**新增 host 测试**（3 个文件）：`boot_disk_manifest_test.c`、
`boot_disk_load_test.c`、`include/armada_disk_boot_fixture.h`，
并在 `device_info_test.c` / `boot_settings_test.c` 里补了 elish 用例。

### 1.3 正式 initramfs：自制 init（阶段 2）

**关键依据**：合并后的 elish 7.2.6 内核里，UFS 主机驱动
（`ufs-qcom` / `ufshcd-core`）和 ext4 都是**内建**的
（见 `lib/modules/7.2.6/modules.builtin`），elish 的设备树也有 UFS 主机
节点 `ufshc@1d84000`（compatible `qcom,sm8250-ufshc`）与
`qcom,sm8250-qmp-ufs-phy`。

也就是说，从内部 UFS 引导时 initramfs **不需要加载任何存储模块**就能认出
rootfs 分区——这正是 dracut 在这里能提供的主要价值。剩下的只是一次挂载 +
一次 switch_root，自制 init 更小、更可控，也**不需要 ARM64 容器**。

新增文件：

| 文件 | 行数 | 作用 |
| --- | --- | --- |
| `devices/xiaomi-elish/rootfs/init-rootfs.c` | 635 | initramfs 里的静态 aarch64 init |
| `devices/xiaomi-elish/rootfs/build-initramfs.py` | 229 | 编译 + newc cpio 打包（复用 `build_min_initramfs.py` 的打包器） |

**rootfs 定位顺序**：

1. 内核命令行的 `root=`：`PARTLABEL=` / `UUID=` / `LABEL=` / 设备路径；
2. 兜底按 ext4 label 扫全盘分区（USB 引导路径，匹配 `elish-root`）。

`PARTLABEL=` 走 `/sys/class/block/<part>/uevent` 的 `PARTLABEL=` 字段；
`UUID=` 读 ext4 超级块的 filesystem UUID（@0x68）、`LABEL=` 读 label（@0x78）、
魔数在 @0x38。**挂载前用 `is_ext4()` 校验**——M4.2 踩过内部 UFS 与 USB 盘
都叫 `sd*` 的坑。

**switch_root 顺序**：`bind mount /dev /proc /sys` → `chdir(/newroot)` →
`chroot(".")` → `exec /sbin/init`。顺序不能换：早先用 `MS_MOVE` 搬挂载点，
initramfs 里没有对应目录，必然失败（v1–v3 教训）。

**USB 引导形态保留**：`elish.usb=1` 才加载 USB PHY/dwc3 模块
（`phy-qcom-snps-femto-v2.ko`、`dwc3-qcom-legacy.ko`、`dwc3-qcom.ko`——
模块名是 M4.2 实机调试出来的），并把 USB 模块打进 initramfs。

**dracut 路线保留**（`build-initramfs.sh`）作为将来改用 **btrfs + OSTree 部署**
时的升级路径——那时才需要 ostree 支持与 systemd/udev 工具链。本机 dracut 的
阻塞照旧（podman rootless 起不来、binfmt 没注册、宿主 dracut 没有 ostree 模块、
上游镜像里的 `initramfs.img` 是 x86 的 early-microcode cpio）。

### 1.4 boot 打包器按机型参数化（阶段 2）

`system_files/usr/libexec/armada/kshim-build-boot.py` 原来把机型写死成 Elden
（`INSTALLED_ELDEN_DT_REL`、`REQUIRED_COMPATIBLE`）。现在改成 `--board`
参数化，**默认 `TB322FC`**，保证旧行为零变化。

| profile | required compatible | DTB 路径 | boot 头 | repacker | boot_size |
| --- | --- | --- | --- | --- | --- |
| `TB322FC` | `lenovo,elden` + `qcom,sm8750` | `qcom/sm8750-lenovo-elden.dtb` | v4 / 1584 | `repack_boot_v4.py` | 96 MiB |
| `ELISH` | `xiaomi,elish` + `qcom,sm8250` | `qcom/sm8250-xiaomi-elish-csot.dtb` | v3 / 1580 | `repack_boot_v3.py` | 128 MiB |

`--repacker` 从必需变成可选，缺省按 `--board` 解析。
`armada-kshim-prepare` 转发 `--board`。

ELISH profile 额外带三处 elish 特有的事实：

1. **原厂 ramdisk 逐字保留**。v4 假定 `ramdisk_size = 0`；elish 原厂 boot
   带 436208005 字节 ramdisk。于是 AVB `original_image_size` 的算法、
   kernel 之后的 padding 语义都跟 v4 不同，检查项分别改成
   `boot:ramdisk-preserved` / `boot:ramdisk-tail-padding`。
2. **Linux Image 的 `text_offset` 要重定位**。elish 原厂用 `0x80000`，主线
   vmlinuz 用 `0x0`；packer 要求第二个 Linux Image 的 `text_offset` 残差与
   Android base 同余才能放到 2 MiB 边界。v3 脚本早就处理了这一点，
   v4 驱动没有，所以打包报 `cannot satisfy Linux Image alignment`。
   kShimC 启动时不消费这个头字段，所以**只改打包副本的元数据**，
   源 vmlinuz 不动。profile 用 `relocate_text_offset` 控制，TB322FC 为 `False`。
3. **192 MiB 证据预算**（`--raw-profile xbl-evidence`，默认关闭）。

   > **该预算不是实测的 loader 上限。** 依据是 elish XBL 里的内存映射行
   > `0xA0000000, 0x10000000, "Kernel", AddMem, SYS_MEM, SYS_MEM_CAP, Reserv,
   > WRITE_BACK_XN`（256 MiB），192 MiB 只是它下面的保守上限；而 ABL 的
   > fallback `PCD RamdiskEndAddress=0x05600000` 要小得多。默认仍保持
   > 保守的 128 MiB，与 v3 驱动一致。

### 1.5 正式 rootfs 与 capsule

`devices/xiaomi-elish/rootfs/build-rootfs.sh`（839 行）：干净的 root 树 +
boot capsule。产物：

| 产物 | 位置 | 大小 |
| --- | --- | --- |
| 干净 root 树 | `_build/elish-m4/rootfs/elish-rootfs-clean/` | ~11 GB |
| 正式 initramfs | `_build/elish-m4/rootfs/initramfs-official-v1.cpio.gz` | 262024 B |
| boot capsule | `_build/elish-m4/rootfs/capsule/` | — |
| 验证过的 rootfs | `_build/elish-m4/rootfs/elish-rootfs.ext4` | 20 GB，label `elish-root` |

capsule 的 `SHA256SUMS` 五项全部自校验通过；`capsule-status.json` 的
`initrd_state` 已从 `missing` 改为 `verified`，`known_gaps` 换成了当前真实
的缺口。

## 2. 验证证据

### 2.1 测试

| 套件 | 结果 |
| --- | --- |
| kShim host 测试 `ctest --test-dir build/host` | **86/86 通过**（373 s） |
| Python `unittest discover -s tests -p 'test_update_*.py'` | **952 项全绿**（skipped=126） |
| 其中 `tests/test_update_boot_board_profiles.py` | 23 项，新增断言覆盖 v3 头参数、`relocate_text_offset`、证据预算的 opt-in 行为 |

### 2.2 ELISH installed 布局打包

```
offline verification PASSED
```

- **404 项**离线检查全通过
- `boot.img` 134217728 字节
- sha256 `7b07b4cfb6564315a058a352b585c527a58ccbd027b1f2e28aa8732664731bc1`
- packed kernel 137429452 字节（超过保守的 128 MiB 上限，故需证据预算开关）

### 2.3 TB322FC 零变化回归

改动前后用**完全相同的输入**各跑一遍：

- 240 项检查的序列**逐项一致**（唯一差异是输出目录名出现在一条 detail 里）
- `boot.img` / `PackedKernel` / `PackedKernel.gz` 三个产物的 sha256
  **逐字节相同**

### 2.4 initramfs

| 检查 | 结果 |
| --- | --- |
| cpio newc 解包 | 14 条目，TRAILER 位置正确，`init` 是 aarch64 静态可执行 |
| QEMU 冒烟 | `qemu-system-aarch64 -M virt -cpu cortex-a53` 启动，`ARMADA-ROOTFS:` 日志 → 进入等待 rootfs 循环 |
| capsule 自校验 | `SHA256SUMS` 5 项全部匹配 |

> QEMU 的 `virt` 机器没有真实块设备，日志里 `block devices=0` 是预期的；
> 它验证的是 init 自身能启动并进入定位循环，**不是** rootfs 挂载。

## 3. 已知缺口（阶段 1–2 结束时）

| # | 项目 | 状态 | 归属 |
| --- | --- | --- | --- |
| 1 | 安装器适配 elish | `armada-installer` 假定单设备、512 字节扇区；elish 是 6 个 LUN、4096 字节扇区 | 阶段 3 |
| 2 | boot 容量 | packed 137 MB > 保守 128 MiB；用 `--raw-profile xbl-evidence` 绕过（**非实测上限**） | 阶段 3 |
| 3 | OTA 签名 | manifest 公钥在仓库里（`system_files/etc/pki/containers/armadaos-freedom.pub`），**私钥不在仓库** | 阶段 3 |
| 4 | SM8250 UFS/SMMU profile | 未实测，`native_board()` 保持不含 ELISH | 阶段 3（需真机） |
| 5 | 实机验证 | 整套装机流程没有在真机上跑过 | 阶段 3（需真机） |
| 6 | DSP remoteproc 固件 | `request_firmware failed: -2`，音频/传感器不可用 | M5 |
| 7 | 内核噪声 | `DSI PLL(0) lock failed`、`orphan reparent failed: -110`、`pmic-spmi probe failed -5` | M4.2 遗留 |
| 8 | 充电/电量、WiFi/BT、相机节点 | 未做 | M5/M6 |

## 4. elish 内部存储的实测布局

以下数字来自原厂固件包 `elish_images_OS1.0.2.0.TKYCNXM_13.0/images/` 里的
`partition.xml`（`SECTOR_SIZE_IN_BYTES = 4096`）与 `gpt_backup*.bin`，
不是推测。

**内部 UFS 有 6 个 LUN**，安装器只操作 LUN 0：

| LUN | 内容 | 关键分区 |
| --- | --- | --- |
| 0 | HLOS（Android） | `cust` 1 GiB、`super` 8.5 GiB、**`userdata` 12 GiB（末位，grow-to-fill）**、`rescue` 128 MiB |
| 1–3 | 小分区 | 合计 < 32 MiB |
| 4 | 固件 | **`boot_a` 192 MiB、`boot_b` 192 MiB**、`vendor_boot_a/b` 96 MiB、`dsp_a/b` 64 MiB、`modem_a/b` 448 MiB |
| 5 | 其他 | < 32 MiB |

**这里修正了阶段 1–2 的一个判断**：此前认为「elish 上没有 `userdata`、是
纯动态分区布局」是**错的**。`userdata` 存在（LUN 0 末位分区，按
`GROW_LAST_PARTITION_TO_FILL_DISK=true` 撑满剩余空间）。这直接改变了安装器
的适配方向——不是「另找地方划 root」，而是**和原仓库一样缩容 userdata、
在它之后划分区**。

另外，`stock boot.img` 是 128 MiB，而 `boot_a` / `boot_b` 分区各 **192 MiB**
（192 MiB 来自 `partition.xml`，GPT 备份里算出来是 24 MiB 是因为当时按
512 字节扇区折算，误导）。所以 boot 分区本身还有 64 MiB 余量。

## 5. 阶段 3 计划

### P0：安装器适配 elish（最关键）

原仓库的安装语义是：

- `userdata` **之前**的所有分区原样保留（含 stock boot 分区）；
- `userdata` 缩容到 `--userdata-gib`，**在它之后**划
  ESP(512 MiB, FAT) / ARMADA_BOOT(1 GiB, ext4) / ARMADA_ROOT(≥32 GiB, btrfs)；
- 装好后 Android 仍从自己那个**未被改动的** boot 分区原生启动。

映射到 elish 正好成立：

| 原仓库 | elish |
| --- | --- |
| stock boot 分区（保留） | **LUN 4 的 `boot_a` / `boot_b`**（保留，Android 原生启动） |
| `userdata`（缩容） | LUN 0 的 `userdata`（缩容） |
| ESP / ARMADA_BOOT / ARMADA_ROOT | 划在 LUN 0 的 `userdata` 之后 |

要做的是：

1. **分区发现**：处理多 LUN 与 4096 字节扇区（原仓库的安装器假定单设备、
   512 字节扇区），在 LUN 0 上定位 `userdata` 及其后的空闲区。
2. **保守可回滚的写入顺序**：elish 没有 EDL 9008，刷坏只能 fastboot。
3. `installer-result.json` 与 `kshim-build-boot.py --layout installed` 对接
   （格式已经能吃）。

这一步**可以完全离线推进**：分区发现逻辑与布局判定用 mock GPT 验证。

### P1：把装机路径改成「拆分模型」（重要修正）

阶段 1–2 打的 elish installed `boot.img` 是**单体**的：原厂 Android + shim +
机身 Linux + 诊断 Linux + 两个 DTB + initramfs，raw 137429452 字节（131 MiB）。

但仓库里 TB322FC / TB323FU / TB710FU 用的 ARMADA_BOOT 模型是**拆分**的：

| 位置 | 内容 |
| --- | --- |
| `boot_a` / `boot_b` | 只保留原厂 Android 内核 + ramdisk，加 Freedom 启动器（AospPreserved） |
| `ARMADA_BOOT` | Linux 内核、initramfs、板级 DTB，走 `/armada/boot/<机型>/{manifest.bin,manifest.sig,board.dtb}` + `kernel.img` + `initramfs.img` |

依据：`docs/edl-package.zh-CN.md` 与 `devices/lenovo-tb710fu/README.md` 的
ARMADA_BOOT 段落；kShim 侧 `src/core/boot_disk_load.c` 已有
`/armada/boot/ELISH/...` 路径表（阶段 1 加的），
`build_files/boot-disk-manifest.py` 也已登记 `ELISH: 4`。

**这个修正顺带解决了 137 MB 的容量问题**：单体镜像的 131 MiB raw 里，
52.3 MiB 是原厂 Android base 内核；拆开后 boot 镜像只剩 base + shim，
raw 约 57 MiB。

### P2：boot 与 ARMADA_BOOT 容量（已定）

| 对象 | 定值 | 依据 |
| --- | --- | --- |
| boot.img（写入 `boot_a`/`boot_b`） | **128 MiB** | 与原厂 stock 同尺寸；`boot_a`/`boot_b` 各 192 MiB，留 64 MiB 余量，以后要涨不必重分区 |
| ARMADA_BOOT 分区 | **1 GiB** | 沿用原仓库（`BOOT_SIZE = GIB`，且有 `must be exactly 1 GiB` 校验） |

**关键在于别把镜像做大，而是把载荷拆开**——真正卡住的是 loader 内存预算，
不是分区大小：

| 载荷 | raw 大小 | 对照 |
| --- | --- | --- |
| 单体（现状） | 131 MiB | 超保守 128 MiB → 需要 `--raw-profile xbl-evidence` |
| 拆分后（Android + shim） | ~57 MiB | 保守 128 MiB ✓，ABL fallback `PCD RamdiskEndAddress=0x05600000`（86 MiB）✓ |

也就是说，**那条从未实测的 192 MiB「证据预算」可以退出关键路径**——
它是按 XBL 内存映射行推断的，而 ABL 的 fallback 只有 86 MiB，只有拆载荷
才真正稳妥。

Linux 载荷走 ARMADA_BOOT 时另有独立预算：`boot-disk-manifest.py` 限制
kernel ≤ 128 MiB、`KSHIM_KERNEL_CAP = 130 MiB`（`text_offset + image_size`），
initramfs ≤ 128 MiB，DTB ≤ 256 KiB。当前 kernel 65 MB（含 `text_offset`
0x80000）、initramfs 262 KB、DTB 128 KB，均有大量余量。

### P3：OTA 签名通道

签名链路已核实：

- **签名**：`make-edl-raw-package.py` 的 `_sign_disk_record()` 调
  `cosign sign-blob --yes --key env://COSIGN_PRIVATE_KEY --tlog-upload=false`；
- **验签**：`openssl dgst -sha256 -verify <公钥> -signature <DER>`，
  公钥是 P-256；
- **信任锚**：`system_files/etc/pki/containers/armadaos-freedom.pub`，
  编译期由 `build-edl-runtime.sh` 生成 `armada_disk_boot_key.h`
  （`armada_disk_boot_key[65]`）编进 kShim；运行时 `signature.py` 用
  `/etc/pki/containers/armadaos-freedom.pub`。

要做的是：

1. 生成新的 P-256 密钥对，**私钥留在本机受限目录、不进仓库**，公钥替换
   仓库里那份；
2. 用新公钥**重编 kShim runtime**，并重打所有 boot 产物与包；
3. 本机缺 `cosign`，需先安装（走代理）；
4. 然后在 elish 上验证 `armada-kshim-sync` / `bootimg-update` /
   `update-reserve` / `esp-rename`。

### P4：实机验证

装机 → UFS 引导进桌面 → Android 保留与回退 → OTA 升级/回滚。
需要真机，且要注意：

- **写内部 UFS 前先备份现有 GPT**，分区实验用可回滚副本；
- agent shell 无 root、碰不到 `/dev/sda`，刷 U 盘要你在宿主机 `sudo dd`；
- 保留可恢复的 fastboot 路径；
- 顺带实测 SM8250 的 UFS/SMMU 参数，解冻 `native_board()`。

## 6. 仓库与流程事项

- 提交 `0e7090b4` 已推送到 `origin/feat/elish-m4`，工作区干净。
- 产物命名带版本号，保留旧版本目录便于回溯；`report.json` + `--source-label`
  作为来源追溯。
- 所有 boot 镜像走 `fastboot boot <img>` 启动；`default_index=1` / `Image-01` /
  8000 ms 超时。
- **不要把 TB323FU 或 elish 的离线验证写成实机通过**——本文所有 404 / 952 /
  86 项数字都属于离线证据。

## 7. 决策记录（2026-12-22）

| # | 议题 | 决策 | 落点 |
| --- | --- | --- | --- |
| 1 | OTA manifest 签名密钥 | **自建一套** | 新 P-256 密钥对；公钥替换仓库那份，私钥留在本机不进仓库；需重编 runtime 与全部产物 |
| 2 | boot 容量 | **boot.img = 128 MiB，ARMADA_BOOT = 1 GiB**；真正要做的是拆分载荷而非放大镜像 | P1 + P2 |
| 3 | Android 保留形态 | **符合原仓库**：userdata 之前的所有分区（含 `boot_a`/`boot_b`）原样保留，Android 从自己未被改动的分区原生启动；userdata 缩容 | P0 |
| 4 | DSP remoteproc 固件 | **接受音频/传感器不可用**，延后到 M5 | M4.2 树的 `firmware` 叶子已置为 paused |

决策 1 的补充事实：**仓库里没有任何私钥**（全仓库无 `.key` / `.pem` 私钥文件），
所以现状根本签不出 manifest —— 自建不只是「更干净」，而是唯一可行路径。
现有公钥是 P-256（prime256v1），验签走 openssl，与 cosign 签出的 DER 兼容。

决策 2 的补充事实：阶段 1–2 记的「elish 上没有 `userdata`」是**错的**，
`userdata` 在 LUN 0 末位且 grow-to-fill；这让「照搬原仓库语义」成为可能。
详见 §4。

### 7.1 2026-12-23 补充：出厂 GPT 与安装器适配

原厂固件包自带**出厂 GPT 的完整副本**（`gpt_both0..5.bin` 等），已离线解析并
固化为 `devices/xiaomi-elish/data/gpt-lun{0..5}.json`，工具为
`devices/xiaomi-elish/tools/parse_gpt.py` 与 `tools/gpt_diff.py`。
交叉验证一致：解析出的 `boot_a` 起始 LBA = 145030 与原厂 `rawprogram4.xml` 吻合。

由此补充三条事实：

| # | 事实 | 影响 |
| --- | --- | --- |
| 5 | LUN 4（固件 LUN）总容量仅 2.005 GiB，可用区**零空闲段** | `ARMADA_BOOT`（1 GiB）**放不进 LUN 4**，只能落在 LUN 0 的 userdata 之后 —— 与原仓库模型一致，不构成新增问题 |
| 6 | 出厂 `userdata` 在 GPT 里是**空区间**（size=0），Android 首次启动才重写 GPT 撑满 LUN 0 | 出厂 GPT 的 10.250 GiB **不是 LUN 0 真实容量**；**LUN 0 真实容量 C 是装机可行性的唯一关键未知量**，须由 9008 读设备 GPT 得到 |
| 7 | `armada-installer` **无任何型号分支**，`ExistingTarget` 硬编码「userdata 正好 128 GiB」 | elish 需参数化；另有 `layout()` 在 userdata 空区间时把自身算进 `tail` 的边界误判 |
| 8 | **决策 3 与拆分模型存在分歧，待裁决** | ABL 只从 `boot_a`/`boot_b` 加载 `boot.img`，不写这两个槽 kShim 就无法启动，因此决策 3 的「boot_a/boot_b 原样保留」字面不可行。原仓库 TB710FU 语义是**只写 `boot_a`**（`armada-kshim-sync` 明确不碰 `boot_b`），`boot_b` 保持原厂供 Android 原生启动。**建议按此执行**，见 `INSTALLER-ELISH-ADAPTATION.md` §3.1；裁决前不启动 boot.img 制作 |

完整分析见 [INSTALLER-ELISH-ADAPTATION.md](INSTALLER-ELISH-ADAPTATION.md)，
采集方案见 [READONLY-COLLECTION-PLAN.md](READONLY-COLLECTION-PLAN.md)。

> **2026-12-28 更正**：第 6 条中「须由 9008 读设备 GPT 得到」已不成立——
> 9008 存在小米私有 RSA-2048 认证门，无厂商 token 不可达（详见
> [READONLY-COLLECTION-PLAN.md](READONLY-COLLECTION-PLAN.md) §1.1）。
> 采集改走 **adb 读 `/sys/block/sda/size`**（首选）→ `fastboot boot` 本仓库
> Linux 后读 sysfs（次选）→ `fastboot getvar`（再次）。
> 同硬件公开实测参考（256 GB SKU）：C = 236.05 GiB，`userdata` 起于
> LBA 6,619,136，实测 `userdata` 210.75 GiB ⇒ Android 可留 ~177 GiB，
> **装机可行**；本机实测值待设备接入后回填。

## 8. 参考

- [M6 计划与阶段 1–2 细节](M6-PLAN.md)
- [rootfs 构建流程与 initramfs 方案](../rootfs/README.md)
- [M4 完成记录](M4-PLAN.md)：驱动共存与桌面校准。
- [M3 完成记录](M3-NEXT-STEPS.md)：pmOS 适配、固件、实机触摸结果。
