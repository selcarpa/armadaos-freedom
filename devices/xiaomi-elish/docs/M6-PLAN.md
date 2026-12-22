# elish M6 计划：装机刷入（阶段 1–2 已完成）

> M6 的目标是把 elish 从「临时 USB rootfs」推进到「ARMADA_BOOT 磁盘安装 + OTA」。
> 本文只覆盖**阶段 1、阶段 2**；阶段 3+ 见 §5。

## 1. 阶段 1：模型能力表与 kShim 磁盘引导

### 1.1 模型能力表

`system_files/usr/lib/armada/updates/models.py` 增加 `ELISH`：

| 字段 | 值 | 说明 |
| --- | --- | --- |
| `board_id` | 4 | 分配表：TB322FC=1 / TB323FU=2 / TB710FU=3 / ELISH=4 |
| `compatible` | `xiaomi/elish` | |
| `soc` | `sm8250` | |
| `disk_boot` | True | |
| `mirrored_boot` | False | |
| `gbl_envelope` | False | |
| `offline_upgrade` | True | |

**EDL profile 不补**：elish 进不了 9008（没有 EDL 通道），补了也不会被用到，
反而会让人以为有一条救砖路。新增常量

```python
WITHOUT_EDL_CHANNEL_MODELS = frozenset({"ELISH"})
```

相关的 5 处断言改成**精确不变量**（"恰好这些机型没有 EDL 通道"），而不是
"这些机型没有"——否则再加一个机型时，旧的宽松断言会静默通过。

### 1.2 kShim 磁盘引导

| 文件 | 改动 |
| --- | --- |
| `device_info.h` | 4 个 `_Static_assert` 锁死 board id 映射，防止以后误改 |
| `boot_disk_manifest.c` | manifest 白名单接受 board id 4 |
| `boot_disk_load.c` | 路径表加入 ELISH |
| `storage_settings_native.c` | `native_board()` **不含** ELISH（见下） |

`native_board()` 不放行 ELISH 的原因：elish 的 SM8250 UFS/SMMU 实机参数还没测，
而这条路径直接决定 UFS 控制器怎么初始化。没测过就放行，代价是刷砖且无 EDL
可救。代码里写了明确的解冻条件注释。

### 1.3 kShim host 测试

`ctest --test-dir build/host` → **86/86 通过**。

过程中修掉一个测试自身的缺陷：`tests/boot_disk_manifest_test.c` 的
`test_structural_rejections()` 在把 `key[0]` 改成 0x02 之后**没有恢复**，
后面的断言（期望 11/12/13）实际全部撞在公钥检查（返回 10）上——测试是"绿"的，
但没有测到它声称要测的东西。

另外独立验证了 fixture 的真实性：用 `cryptography` 确认
`armada_fixture_signature` 是**真实有效的 ECDSA-P256 over SHA256(manifest)**，
且篡改 manifest 一个字节会被正确拒绝。

## 2. 阶段 2：正式 rootfs 与固件包

### 2.1 正式 initramfs（自制 init，不走 dracut）

关键事实：**elish 的合并内核里 UFS 主机驱动与 ext4 都是内建的**
（`lib/modules/7.2.6/modules.builtin`），elish 的 DTB 也有 UFS 主机节点
`ufshc@1d84000`。也就是说从内部 UFS 引导时，initramfs 不需要加载任何存储模块
就能认出 rootfs 分区——这正是 dracut 在这里能提供的主要价值。

剩下的只是一次挂载 + 一次 switch_root，自制 init 更小、更可控，也不需要
ARM64 容器。

新增文件：

| 文件 | 作用 |
| --- | --- |
| `devices/xiaomi-elish/rootfs/init-rootfs.c` | initramfs 里的 init（约 570 行，静态 aarch64） |
| `devices/xiaomi-elish/rootfs/build-initramfs.py` | 编译 + 打包（复用 `build_min_initramfs.py` 的 newc 打包器） |

**rootfs 定位顺序**：

1. 内核命令行的 `root=`：`PARTLABEL=` / `UUID=` / `LABEL=` / 设备路径；
2. 兜底按 ext4 label 扫全盘分区（USB 引导路径，匹配 `elish-root`）。

`PARTLABEL=` 走 `/sys/class/block/<part>/uevent`；`UUID=`/`LABEL=` 读 ext4
超级块（UUID@0x68 / label@0x78 / magic@0x38）。挂载前用 `is_ext4()` 校验，
避免挂错分区——M4.2 踩过内部 UFS 与 USB 盘都叫 `sd*` 的坑。

**switch_root 顺序**：`bind mount /dev /proc /sys` → `chdir(/newroot)` →
`chroot(".")` → `exec /sbin/init`。顺序不能换：早先用 `MS_MOVE` 搬挂载点，
initramfs 里没有对应目录，必然失败（v1–v3 教训）。

**USB 引导形态**保留：`elish.usb=1` 才加载 USB PHY/dwc3 模块
（`phy-qcom-snps-femto-v2.ko`、`dwc3-qcom-legacy.ko`、`dwc3-qcom.ko`，
模块名是 M4.2 实机调试出来的）。

**产物**：`initramfs-official-v1.cpio.gz`，262024 字节，
sha256 `de9ed7425edab8a0689e8309e3f96efe8c112cecef93a2d0922c21f8556c8247`，
体积上限 12 MiB，固定 mtime 的 gzip 保证可复现。

**离线验证**：

| 检查 | 结果 |
| --- | --- |
| cpio newc 解包 | 14 条目，TRAILER 位置正确，`init` 是 aarch64 静态可执行 |
| QEMU 冒烟 | `qemu-system-aarch64 -M virt -cpu cortex-a53` 启动，`ARMADA-ROOTFS:` 日志 → 进入等待 rootfs 循环 |
| capsule 自校验 | `SHA256SUMS` 5 项全部匹配 |

> QEMU 的 `virt` 机器没有真实块设备，日志里 `block devices=0` 是预期的；
> 它验证的是 init 自身能启动并进入定位循环，**不是** rootfs 挂载。

dracut 路线（`build-initramfs.sh`）完整保留，作为将来改用 **btrfs + OSTree
部署**时的升级路径——那时才需要 ostree 支持与 systemd/udev 工具链。

### 2.2 boot 打包器的机型参数化

`system_files/usr/libexec/armada/kshim-build-boot.py` 原来把机型写死成 Elden
（`INSTALLED_ELDEN_DT_REL`、`REQUIRED_COMPATIBLE`）。现在改成 `--board`
参数化，默认 `TB322FC` 保证旧行为零变化。

| profile | required compatible | DTB 路径 | boot 头 | repacker | boot_size |
| --- | --- | --- | --- | --- | --- |
| `TB322FC` | `lenovo,elden` + `qcom,sm8750` | `qcom/sm8750-lenovo-elden.dtb` | v4 / 1584 | `repack_boot_v4.py` | 96 MiB |
| `ELISH` | `xiaomi,elish` + `qcom,sm8250` | `qcom/sm8250-xiaomi-elish-csot.dtb` | v3 / 1580 | `repack_boot_v3.py` | 128 MiB |

`--repacker` 从必需变成可选，缺省按 `--board` 解析。

### 2.3 本轮挖出来的 elish 事实

**elish 原厂 boot 是 v3 header（1580 字节），TB322FC 是 v4（1584 字节）。**
这不是参数差异，而是整套打包语义都不同：

1. **原厂 ramdisk 要逐字保留**。v4 假定 ramdisk_size = 0；v3 的原厂 boot 带
   436208005 字节 ramdisk。于是 AVB `original_image_size` 的算法、
   kernel 之后的 padding 语义都跟 v4 不同，检查项分别改成
   `boot:ramdisk-preserved` / `boot:ramdisk-tail-padding`。
2. **Linux Image 的 `text_offset` 要重定位**。elish 原厂用 `0x80000`，主线
   vmlinuz 用 `0x0`；packer 要求第二个 Linux Image 的 `text_offset` 残差与
   Android base 同余才能放到 2 MiB 边界。v3 脚本早就处理了这一点
   （`build_linux_boot_v3.py` 的 `relocated`），v4 驱动没有，所以打包报
   `cannot satisfy Linux Image alignment`。
   kShimC 启动时不消费这个头字段，所以**只改打包副本的元数据**，源 vmlinuz 不动。
   profile 里用 `relocate_text_offset` 控制，TB322FC 为 `False`。
3. **boot 分区是 192 MiB，stock 镜像才是 128 MiB**。packed kernel 约
   137 MB，超过保守的 128 MiB 上限。新增 `--raw-profile xbl-evidence` 开关，
   用 elish XBL 的内存预留推断出 192 MiB 的证据预算。

   > **该预算不是实测的 loader 上限。** 依据是 elish XBL 里的内存映射行
   > `0xA0000000, 0x10000000, "Kernel", AddMem, SYS_MEM, SYS_MEM_CAP, Reserv,
   > WRITE_BACK_XN`（256 MiB），192 MiB 只是它下面的保守上限；而 ABL 的 fallback
   > `PCD RamdiskEndAddress=0x05600000` 要小得多。默认仍然保持保守的 128 MiB，
   > 与 v3 驱动一致。

### 2.4 验证结果

**ELISH installed 布局**：404 项离线检查全通过，产出
`boot-elish-installed-v1/boot.img`，134217728 字节，
sha256 `7b07b4cfb6564315a058a352b585c527a58ccbd027b1f2e28aa8732664731bc1`。

**TB322FC 回归**：改动前后用完全相同的输入跑了一遍，240 项检查的序列逐项
一致（唯一差异是输出目录名出现在一条 detail 里），`boot.img` /
`PackedKernel` / `PackedKernel.gz` 三个产物的 sha256 **逐字节相同**。

**Python 测试**：`python3 -m unittest discover -s tests -p 'test_update_*.py'`
→ 947 项全绿。

> ⚠️ 以上都是**离线字节级校验**，不等于实机可用。

## 3. 阶段 2 的已知缺口

| # | 项目 | 状态 |
| --- | --- | --- |
| 1 | 安装器适配 elish | `armada-installer` 还没认 elish 的内部 UFS（6 个 LUN、4096 字节扇区）；`installer-result.json` 目前是模板 + 离线模拟值 |
| 2 | boot.img 容量 | packed kernel 137429452 字节 > 保守的 128 MiB 上限，需要 `--raw-profile xbl-evidence`；长期靠拆分载荷解决（见 M6-NEXT-STEPS.md §5） |
| 3 | EDL 救砖 | elish 没有 EDL 通道，写入顺序必须保守可回滚 |
| 4 | OTA 通道 | ARMADA_BOOT manifest 的签名密钥（`/etc/pki/containers/armadaos-freedom.pub`）与私钥不在仓库；已决定自建一套 |
| 5 | 实机验证 | 整套装机流程没有在真机上跑过 |
| 6 | DSP 固件 | remoteproc 报 `request_firmware failed: -2`，音频/传感器不可用；已决定接受并延后到 M5 |
| 7 | 内核噪声 | `DSI PLL(0) lock failed`、`disp_cc_mdss_pclk*_clk_src: orphan reparent failed: -110`、`pmic-spmi 0-0a/0-0b probe failed -5` 待查 |

> **2026-12-22 更正**：本表原记「elish 没有 `userdata`、是纯动态分区布局」是
> **错的**。`userdata` 存在（LUN 0 末位，grow-to-fill）；`boot_a`/`boot_b`
> 各 192 MiB 在 LUN 4。详见 [M6-NEXT-STEPS.md](M6-NEXT-STEPS.md) §4。

## 4. 阶段 3+ 待办

1. **installer-elish**：识别 elish 内部 UFS 的多 LUN 布局与 4096 字节扇区，
   缩容 userdata 后划 ESP/ARMADA_BOOT/ARMADA_ROOT，保守可回滚的写入顺序。
2. **boot-model-split**：装机路径改成拆分模型——`boot_a`/`boot_b` 只留原厂
   Android 内核 + ramdisk + Freedom 启动器，Linux 载荷走 ARMADA_BOOT 的
   manifest 布局。这样 raw 从 131 MiB 降到约 57 MiB，证据预算可退出关键路径。
3. **ota-key**：自建 P-256 密钥对并替换仓库公钥，用新公钥重编 runtime 与
   全部产物；再验证 `armada-kshim-sync` / `bootimg-update` /
   `update-reserve` / `esp-rename`。
4. **install-verify**：装机 → UFS 引导进桌面 → Android 保留与回退 → OTA 升级/回滚。

## 5. 参考

- [M6 完成记录与阶段 3 计划](M6-NEXT-STEPS.md)：本文的收束版本，含下一阶段 P0–P3。
- [rootfs 构建流程](rootfs/README.md)：正式 rootfs、initramfs 方案与 capsule 结构。
- [M4 完成记录](M4-PLAN.md)：驱动共存与桌面校准。
