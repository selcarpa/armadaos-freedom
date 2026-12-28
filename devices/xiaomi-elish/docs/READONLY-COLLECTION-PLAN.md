# elish 只读采集执行计划（连接设备前定稿）

> **状态**：2026-12-28 定稿。设备当前未连接。
> **规则**：本文件的命令序列是**唯一执行依据**。执行时不得临场改设计；
> 若某步失败，按该步的「失败分支」走，不回头试别的招。
> **硬约束**：全程只读。任何写闪存 / 擦除 / 改分区表 / 改设备状态的命令，
> 除非用户当场明确批准，否则一律不执行（本计划中不含任何此类命令）。
>
> `fastboot boot` 例外说明：它只把镜像载入内存运行，不写任何分区，
> 重启即恢复。本仓库 M2/M3/M4 阶段一直用它做实机验证。

---

## 0. 要拿到什么，为什么

| # | 目标 | 为什么需要 | 现状 |
|---|---|---|---|
| G1 | **LUN 0 真实容量 C** | 装机可行性的唯一关键未知量 | **有公开实测值，但需在本机验证**（见 §1.4） |
| G2 | 设备上的实际分区表 | 确认设备是否还是出厂布局、GPT 是否被 Android 重写过 | **有公开实测值，但需在本机验证** |
| G3 | `boot_a` / `boot_b` 是否原厂未动 | 「Android 保留」策略的第一手证据 | 未采集 |
| G4 | 块设备名 / LUN 数 / 扇区大小 | 校验安装器 `discover_device()` 的 `lsblk` 假设 | 部分已知 |

---

## 1. 已查实的事实（连接前不再重复调查）

### 1.1 认证门真相：EDL 路线是死路（2026-12-28 查实）

2026-12-23 那次连接卡在：

```
RX: <data><log value="ERROR: Only nop and sig tag can be recevied before authentication." /></data>
```

**根因（已定位到字节）**：这条错误串来自**设备端的 Firehose programmer 本身**，
不是 qdl / emmcdl。证据：

- `strings images/prog_ufs_firehose_sm8250_ddr_5.elf` 含该错误串，以及
  `"EDL Authenticate Fail..."`、`"Sig tag random number generation failed"`、
  `"Get signature size failed"`、`"Cannot Read Raw Data Of Signature"`、
  `"EDL Authenticated"`、`"Signature Verification Failed"`、
  `"TargetName Attribute Parse Failed"`。
- 机制：loader 内部生成一次性随机数（nonce），要求 host 用 **RSA-2048
  PKCS#1 v1.5** 对它签名，并以 `<sig TargetName="sig" size_in_bytes="256" verbose="1"/>`
  + 256 字节裸签名发送。
- **私钥是小米持有的**（由厂商服务端签发，属付费 "authorize" 服务）。
  无 token 即无法通过。
- `qdl` 与 `emmcdl` **都不支持** `<sig>` / nop 认证握手（已逐一核对源码）。
- 两个 programmer 的可打印字符串**完全相同**（`comm` 比对过滤后无差异），
  所以**换 programmer 无用**。`ddr_5` 只是 SM8250 的构建标签
  （`QC_IMAGE_VERSION_STRING=BOOT.XF.3.2-00304-SM8250-2`），不是 DDR 选择。
- 这**不是** qdl 的 VIP（Verified Image Program）机制，VIP 报错串完全不同。

⇒ **结论：9008/EDL 不作为采集路径**。仅在用户持有小米 token 时才重提。

### 1.2 原厂刷机流程走 fastboot ⇒ bootloader 已解锁

`flash_all.sh` / `flash_all_except_storage.sh` 全程：

```sh
fastboot getvar product
fastboot flash <part> <file>
fastboot erase <part>
fastboot set_active a
fastboot reboot
```

包内**没有** QFIL/EDL 调用。且本仓库 M2/M3/M4 实机都用 `fastboot boot`
跑通过（`devices/xiaomi-elish/docs/M2-PLAN.md:261` 写明「`adb reboot bootloader`（已解锁）」）。

⇒ fastboot 与 adb 两条通道都可用，**都绕过 Firehose 认证门**。

### 1.3 仓库侧已具备的能力

- 内核：`packages/kernel/config/armada-kernel.config.overrides:77` → `CONFIG_SCSI_UFS_QCOM=y`
- DTS：`packages/kernel/dts/sm8250-xiaomi-elish-common.dtsi:854,864` → `&ufs_mem_hc` / `&ufs_mem_phy` 已启用
- 已验证 boot 镜像：`_build/elish-m3/boot-touch-test-v9/boot-ktz-touch-test-v9.img`
  （M2/M3/M4 实机跑过）

⇒ **`fastboot boot` 本仓库 Linux 后，可以在系统内直接读 UFS 块设备**，
这是不依赖 Android、不依赖 EDL 的最强路径。

### 1.4 同硬件的公开实测数据（**待本机验证**）

来源：UniXNU 项目的 elish 实机记录（2026-11-23，M2105K81AC，与本机同机型）：

| 项 | 实测值 |
|---|---|
| `/dev/block/sda` 容量 | **253,461,790,720 B** = 236.05 GiB |
| 逻辑块大小 | 4096 B |
| 总 LBA | 61,880,320 |
| GPT 主头 / 数组 | LBA 1 / LBA 2 |
| GPT 备头 / 数组 | LBA 61,880,319 / 61,880,315 |
| `userdata`（分区 34） | LBA **6,619,136** – 61,870,314，226,308,829,184 B |
| 主 GPT 导出 SHA-256 | `b8b416c188f9ee5cca9146ad19068b975c0eba949dfde5e950166577189ff08a` |
| 备 GPT 导出 SHA-256 | `f72f278000f453775369dcad13cdfe458e5e08ee445907b07af1e149b99c2845` |
| 运行时 UFS 控制器 | `1d84000.ufshc`，MMIO `0x1d84000+0x3000`，PHY `0x1d87000` |

**该来源的采集命令（可原样复用）**：

```sh
adb shell 'blockdev --getsize64 /dev/block/sda; blockdev --getss /dev/block/sda'
adb exec-out 'dd if=/dev/block/sda bs=4096 skip=1 count=5 2>/dev/null' > primary.bin
adb exec-out 'dd if=/dev/block/sda bs=4096 skip=61880315 count=5 2>/dev/null' > backup.bin
```

> ⚠️ **这套数字来自 256 GB 机型。本机可能是 128 GB SKU，容量必然不同，
> 必须实测，不得直接套用。**
>
> ⚠️ 另一个重要差异：实测 live 几何里 `userdata` 从 LBA 6,619,136 起
> （偏移 25.25 GiB），而**出厂模板**里 `userdata` 在 LBA 2,686,976（偏移 10.25 GiB）。
> 说明**出厂 `gpt_both*.bin` 只是模板，不是设备真实几何**——
> `partition.xml` 的 `GROW_LAST_PARTITION_TO_FILL_DISK=true` 会让刷机工具
> 按真实磁盘重排整个 LUN0。所有基于模板的分区推算都**必须用实测值替换**。

### 1.5 出厂模板 GPT（仅作基线参考，不能当真实几何）

| LUN | 角色 | 模板容量 | 分区数 |
|---|---|---|---|
| 0 | 安装器操作对象 | 10.250 GiB | 34 |
| 1 | xbl_a / xbl_config_a | 8.5 MiB | 3 |
| 2 | xbl_b / xbl_config_b | 8.5 MiB | 3 |
| 3 | cdt / ddr / mdmddr | 3.25 MiB | 5 |
| 4 | 固件（boot_a/boot_b/vendor_boot_a/dtbo_a/…） | 2.005 GiB | 66 |
| 5 | modemst / fsg / mdm efs | 32 MiB | 11 |

- 六个 LUN 可用区**全部占满，零空闲段**（模板口径）。
- **LUN4 模板总共只有 2.005 GiB → ARMADA_BOOT(1 GiB) 放不进固件 LUN**，
  只能落在 LUN0 的 `userdata` 之后（与原仓库模型一致，非新增问题）。
- 模板 LUN0 中 `userdata` 是**空区间**（LBA 2686976..2686975，size=0）。
- 模板 LUN0 声明 `userdata` = 12.000 GiB（`partition.xml` 的 `size_in_kb="12582912"`），
  而 `rawprogram0.xml` 给它 `num_partition_sectors="0"` / `size_in_KB="0"`
  → 长度由刷机工具按真实磁盘算出。

---

## 2. 上一次连接（2026-12-23）的教训

1. **不要在设备连接后才做方案设计。** 上次是"连上→试 qdl→撞墙→再试 emmcdl
   →再试 reset"，全程在设备上试错，还把设备留在 Firehose 模式。
   本次改为：**所有路径先离线验证到"命令可直接执行"的程度，再连设备。**
2. **不要在同一个失败方向上重复尝试。** 上次对同一 configure 重试 5 次，
   每次都是同一个 NAK。
3. **优先选协议层更简单的通道。** fastboot / adb 比 Firehose 简单一个量级。
4. **EDL 认证门应离线查清再连设备**——现已查清并排除（§1.1）。

---

## 3. 采集路径（按优先级；**只走一条**，失败按分支降级）

### 路径 A（首选）：Android 运行态的 adb 只读查询

**前提**：设备正常启动进 Android，USB 调试已开。

```sh
# A1. 确认设备
adb devices -l

# A2. LUN 容量 ★ 核心（sysfs 通常 world-readable，无需 root）
adb shell 'for d in /sys/block/sd*/size; do echo "$d $(cat $d)"; done'   # 512 B/sector
adb shell 'blockdev --getsize64 /dev/block/sda 2>/dev/null'              # 需 root 时用
adb shell 'blockdev --getss /dev/block/sda 2>/dev/null'

# A3. 分区全景
adb shell cat /proc/partitions
adb shell 'ls -l /dev/block/by-name/ 2>/dev/null'

# A4. GPT 主/备头（有 root 时）
adb exec-out 'dd if=/dev/block/sda bs=4096 skip=1 count=5 2>/dev/null' > gpt-primary.bin
adb exec-out 'dd if=/dev/block/sda bs=4096 skip=61880315 count=5 2>/dev/null' > gpt-backup.bin

# A5. 关键分区哈希（有 root 时）
adb shell 'sha256sum /dev/block/by-name/boot_a /dev/block/by-name/boot_b 2>/dev/null'
```

**LUN 容量换算**：`/sys/block/sda/size` 单位固定为 **512 字节扇区**（内核 ABI），
乘 512 得字节数；再与 `blockdev --getsize64` 交叉验证，两者应一致。

**失败分支**：

| 现象 | 处理 |
|---|---|
| `adb devices` 空 / unauthorized | 设备未开 USB 调试 → 走路径 B |
| `/sys/block/sd*` 不存在 | Android 未挂载 UFS → 走路径 B |
| 读 `/dev/block/sda` 权限拒绝（无 root） | 只能拿 A2 的 sysfs 与 A3 的 `/proc/partitions`；GPT 读取改走路径 B |
| 设备没进 Android | 走路径 B |

### 路径 B（次选）：`fastboot boot` 本仓库 Linux 后在系统内读 UFS

**前提**：设备在 fastboot 模式；本仓库 Linux 镜像可用。

```sh
# B1. 进 fastboot 并确认
adb reboot bootloader        # 若 adb 可用
fastboot devices -l

# B2. RAM 启动本仓库 Linux（不写任何分区）
fastboot boot _build/elish-m3/boot-touch-test-v9/boot-ktz-touch-test-v9.img

# B3. 在 USB ACM 串口里执行（内核 console=ttyMSM0）
#     依 M2/M3 实机惯例，用 USB ACM 终端交互
cat /sys/block/sd*/size
cat /proc/partitions
blockdev --getsize64 /dev/sda
sgdisk -p /dev/sda
sha256sum /dev/block/by-name/boot_a /dev/block/by-name/boot_b
```

**失败分支**：

| 现象 | 处理 |
|---|---|
| `fastboot devices` 空 | 设备不在 bootloader → 手工按键进 fastboot；仍不行则走路径 C |
| `fastboot boot` 失败（镜像超限/签名） | 换 `_build/elish-m2/final-20261102/boot.img` 等其它已验证镜像 |
| 起来了但没有 shell | 记下串口输出；用 `fastboot reboot` 回到 bootloader → 走路径 C |
| `sgdisk` 不存在 | 用 `cat /proc/partitions` + `blockdev` 替代 |

### 路径 C（再次选）：fastboot 只读查询

```sh
fastboot getvar all 2>&1 | tee fastboot-getvar-all.txt
fastboot getvar partition-size:userdata
fastboot getvar partition-size:super
fastboot getvar partition-size:boot_a
fastboot getvar partition-size:boot_b
fastboot getvar is-userspace
fastboot getvar slot-count
```

**注意**：同机型公开记录称「fastboot getvar did not respond」，
所以本路径**可能完全拿不到数据**——它排在 ADB 与 fastboot boot 之后。

### 路径 D（兜底）：9008 / EDL

**默认不执行。** 见 §1.1：需要小米 RSA-2048 token，qdl/emmcdl 都不支持。
仅当用户持有 token 时才走，且需另行设计 `<sig>` 握手。

### 绝对禁止（除非用户当场明确批准）

`fastboot flash` / `fastboot erase` / `fastboot set_active` / `fastboot flashing lock|unlock`、
`qdl flash` / `qdl provision` / `qdl patch`、`emmcdl -x` / `-b` / `-e` / `-wimei` /
`-SetActivePartition` / `-r`、任何 `dd` 写块设备、任何 `sgdisk -z` / `-d` / `-n` / `-c`。

---

## 4. 执行记录模板

每次执行后在 `devices/xiaomi-elish/data/collect-YYYYMMDD-<路径>/` 下留存：

```
proc-partitions.txt          # A3
sys-block-sizes.txt          # A2
blockdev-sizes.txt           # A2
gpt-primary.bin / gpt-backup.bin   # A4
boot-hashes.txt              # A5
report.json                  # 汇总
```

`report.json`：

```json
{
  "collected_at": "YYYY-MM-DDTHH:MM:SS+08:00",
  "source_label": "elish-readonly-<路径>",
  "path_used": "A|B|C",
  "device_model": "elish",
  "android_build": null,
  "lun0_capacity_bytes": null,
  "lun0_capacity_gib": null,
  "lun0_logical_block_size": null,
  "userdata_start_lba": null,
  "userdata_end_lba": null,
  "userdata_size_bytes": null,
  "boot_a_sha256": null,
  "boot_b_sha256": null,
  "read_only_verified": true,
  "notes": ""
}
```

---

## 5. 已知做不到的事

| 事项 | 原因 |
|---|---|
| SMMU / UFS 寄存器实测、UFS SID | kShim 只在 ABL 环境运行，9008/Android 阶段都拿不到。仍需另开一次 kShim probe 版 runtime 的 boot（`ufs-profile` 叶子） |
| kShim 运行时设备树（真正的那棵） | 固件包内没有含 "elish" 的 DT；`xbl.elf` 里的 "elish" 是机型变体表（ID 47），不是 DT model |
| 9008 上的 GPT / 分区读取 | 小米 RSA-2048 认证门，无 token 不可达（§1.1） |

---

## 6. 与装机决策的关系

- **G1 落地** → 用**实测** C 替换模板推算 → 回填
  `INSTALLER-ELISH-ADAPTATION.md` 的容量算式 → 定 elish 的
  `android_min_gib` / `android_max_gib` → 解 `lun0-capacity` 叶子。
- **G2 落地** → 用**实测**分区表替换模板推算 → 重算 ARMADA 分区落点。
- **G3 落地** → 提供 `boot_a`/`boot_b` 写入方案的**事实依据**，
  但方案本身仍**待用户裁决**（见 `INSTALLER-ELISH-ADAPTATION.md` §3.1）。
- G1/G2/G3 都拿到后 → 才能推进 `boot-model-split` 与 `install-verify`。
