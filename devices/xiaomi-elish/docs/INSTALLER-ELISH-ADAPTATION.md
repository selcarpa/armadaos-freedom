# elish 安装器适配分析（离线，2026-12）

> 目的：在拿到设备之前，把 `armada-installer` 照搬到 elish 时的**布局约束**
> 和**缺口**算清楚。全部结论来自仓库代码 + 原厂固件包离线解析，
> **未经实机验证**。

## 1. 安装器在原仓库的模型

`system_files/usr/libexec/armada/armada-installer` 是一份**无型号分支**的脚本
（`grep elish` 零命中），它对所有设备用同一套布局：

| 常量 | 值 | 含义 |
| --- | --- | --- |
| `ESP_SIZE` | 512 MiB | `ARMADA`（ESP）分区 |
| `BOOT_SIZE` | 1 GiB | `ARMADA_BOOT` 分区 |
| `ROOT_MIN` | 32 GiB | `ARMADA_ROOT` 最小值 |
| `ANDROID_MIN` | 8 GiB | fresh install 时 userdata 最小值 |
| `RESERVE` | 33.5 GiB | ESP + BOOT + ROOT_MIN + 64 MiB |

工作对象是**单个整块设备**（`discover_device()` 用 `lsblk` 找「带 userdata
分区标签的 disk」），实际就是 UFS **LUN 0**。

### 两种安装路径

```
layout()  →  userdata + tail
             tail = 所有 start >= userdata.end 的分区

tail 非空 → mode="occupied" → replace 路径
            删掉 tail 全部，userdata 之后重建

tail 为空 → mode="fresh" → fresh 路径
            userdata 缩到 userdata_gib（8 GiB .. android_max_gib），
            腾出的尾部空间依次放：
              ARMADA      (512 MiB, ESP_TYPE)
              ARMADA_BOOT (1 GiB,  LINUX_TYPE)
              ARMADA_ROOT (剩余,   LINUX_TYPE)
```

`ExistingTarget.make()` 用于**已装好的**机器，校验极严：

- `userdata` 长度必须**正好 128 GiB**
- `ARMADA_BOOT` 必须**正好 1 GiB**
- `ARMADA_BOOT` 必须紧跟在 1 MiB 对齐后的 userdata 之后
- `ARMADA_ROOT` 必须紧跟 `ARMADA_BOOT`
- userdata 之后**不能有其它分区**

## 2. elish 的实际布局（来自出厂 GPT，已离线解析）

见 `devices/xiaomi-elish/data/gpt-lun{0..5}.json` 与 `tools/parse_gpt.py`。

| LUN | 容量 | 分区数 | elish 的角色 |
| --- | --- | --- | --- |
| 0 | 10.250 GiB（出厂 GPT 覆盖范围） | 34 | **安装器操作对象** |
| 1 | 8.5 MiB | 3 | xbl_a / xbl_config_a |
| 2 | 8.5 MiB | 3 | xbl_b / xbl_config_b |
| 3 | 3.25 MiB | 5 | cdt / ddr / mdmddr |
| 4 | 2.005 GiB | 66 | 固件：boot_a/boot_b/vendor_boot_a/dtbo_a/… |
| 5 | 32 MiB | 11 | modemst / fsg / mdm efs |

LUN 0 分区（节选，尾部）：

```
super              417792..2646015    8704.00 MiB
vbmeta_system_a   2646016..2646047       0.12 MiB
vbmeta_system_b   2646048..2646079       0.12 MiB
bk010             2646080..2654207      31.75 MiB
rescue            2654208..2686975     128.00 MiB
userdata          2686976..2686975       0.00 MiB   ← 空区间！
```

## 3. 四个结论

### 结论 1：`ARMADA_BOOT` 只能落在 LUN 0，不能落在 LUN 4

LUN 4（固件 LUN）总容量只有 2.005 GiB，可用区**已被 66 个分区占满，
零空闲段**。1 GiB 的 `ARMADA_BOOT` 放不进去。

这与原仓库模型并不冲突——原仓库的 `ARMADA_BOOT` 本来也就在 LUN 0 的
userdata 之后。elish 只是**排除了「新建独立固件分区」这条选项**，
不是增加了新问题。

### 结论 2：`userdata` 在出厂 GPT 里是空区间，靠 Android 首次启动填充

出厂 `userdata` 的 LBA 是 `2686976..2686975`（size = 0）。真正的大小由
`partition.xml` 的 `GROW_LAST_PARTITION_TO_FILL_DISK=true` 在**首次启动时**
落实——Android 会重写 GPT，把 userdata 撑到填满 LUN 0。

**推论**：出厂 GPT 里的 10.250 GiB **不是 LUN 0 的真实容量**，只是种子表。
真实容量必须从设备读（见 §5）。

### 结论 3：安装器在 elish 上有三处硬编码要处理

| # | 位置 | 现状 | elish 的情况 |
| --- | --- | --- | --- |
| a | `ExistingTarget.make()` L370 | `userdata` 必须**正好 128 GiB** | elish 的 userdata 由 LUN0 真实容量决定，几乎不可能正好 128 GiB |
| b | `ExistingTarget.make()` L378-380 | `ARMADA_BOOT` 紧跟 userdata | 布局同原仓库，**成立** |
| c | `layout()` L172 | `tail = start >= userdata.end` | 出厂未启动的设备上 userdata 空（start > end），**userdata 自身被算进 tail**，误判成 `mode="occupied"` |

其中 (c) 只在「设备从未启动过 Android」时触发；真实送修机都启动过，
实际影响有限，但**值得加一条显式防护**（userdata 空区间应视为 `tail` 空）。

### 结论 4：`boot_a` / `boot_b` 就地覆写，不是新分区

原仓库的 Android 保留链由 `system_files/usr/libexec/armada/armada-kshim-sync`
→ `kshim-write-boot.py` 写入，**只写 `boot_a`**：

- `kshim-write-boot.py` 的 `PART_NAME = "boot_a"`，默认目标
  `/dev/disk/by-partlabel/boot_a`
- 文件头明确："does not mount, format, reboot, call bootc/ostree admin mutation,
  **touch boot_b** or misc, use the network, or alter native BLS ordering"
- `models.py` 里 TB710FU / ELISH 的 `mirrored_boot = False` —— **更新流程永不重写
  raw Android Boot**，只切 `ARMADA_BOOT` 上的签名 Linux generation

elish 的 `boot_a` / `boot_b` 在 LUN 4，各 192 MiB，**已存在**——
装机的 Freedom 启动器是**就地覆写**这些分区，不新增分区、不动 LUN 0 布局。

## 3.1 待裁决：决策 3 与拆分模型的分歧

这里有一个**必须裁决**的分歧点，不是实现细节：

| | 方案 A（原仓库 TB710FU 语义） | 方案 B（拆分模型推演） |
| --- | --- | --- |
| `boot_a` | 写入 kShim 启动器 | 写入「原厂 Android 内核+ramdisk + Freedom 启动器」 |
| `boot_b` | **保持原厂不动** | 同上（也写） |
| 从 `boot_a` 启动 | 只能起 Freedom | 能起 Freedom，也能起 Android |
| 从 `boot_b` 启动 | 只能起 Android | 能起 Freedom，也能起 Android |
| Android 原生启动 | 依赖 `boot_b` 未被改动 | 不依赖单槽完好 |
| 与决策 3 措辞 | 冲突（"boot_a/boot_b **原样保留**"） | 冲突（同样不是"原样"） |
| 与 `mirrored_boot=False` | 一致 | 一致 |

**两个方案都违反决策 3 的字面措辞**（"boot_a/boot_b 原样保留"），
因为 ABL 只会从 `boot_a`/`boot_b` 加载 `boot.img` —— Freedom 的 kShim 必须
在 ABL 之后运行，**不写这两个槽，kShim 就无法启动**。

因此决策 3 的原意更可能是「**保留 Android 可启动链**」（保持 AOSP-preserved
chain 的能力），而非「两个槽一个字节都不动」。

**建议裁决：方案 A**，理由：

1. 它就是原仓库 TB710FU 的行为，决策 3 说「照搬原仓库」；
2. `boot_b` 保持原厂 = Android 侧**零风险**（永不被装机流程触碰）；
3. 单槽 192 MiB 只放 kShim 启动器，制作成本远低于方案 B 的「拆原厂
   Android 内核+ramdisk 再重组」；
4. 方案 A 的代价（`boot_a` 损坏则 Freedom 起不来）可接受——
   `boot_b` 完好时 Android 仍可开机并回刷。

方案 B 的额外代价：从 stock `boot.img` 抽出原厂内核+ramdisk
（阶段 2 已确认 v3 ramdisk = 19,848,135 字节）再重组进新 boot.img，
且两槽各 ~57 MiB 必须落在 ABL fallback
`PCD RamdiskEndAddress = 0x05600000`（86 MiB）之内。

**此项未裁决前不启动 boot.img 的制作。**

## 4. elish 装机后的 LUN 0 布局（推演）

```
| ...出厂前 34 个分区保持不变... | userdata(缩到 N GiB) | ARMADA 512M | ARMADA_BOOT 1G | ARMADA_ROOT 余量 |
                                  ^2686976 LBA                            ^ARMADA_BOOT 起点
```

容量约束（LUN 0 真实容量 = C 字节）：

```
10.25 GiB + N GiB + 512 MiB + 1 GiB + 32 GiB ≤ C
→ N ≤ C - 43.75 GiB
```

`android_max_gib` 由安装器 `info()` 自动算：

```python
maximum = ((userdata.end * sector_size // MIB * MIB) - align_up(userdata.start * sector_size) - RESERVE) // GIB
```

所以 **C 一旦确定，elish 可用的 Android 容量上限立刻可算**，
且 fresh install 路径**无需改代码**即可用（`--userdata-gib`）。

**但 `ExistingTarget` 的 128 GiB 校验（结论 3a）必须参数化**，
否则第二次装机（走 existing 路径）会直接报错。

## 5. 唯一的关键未知量：LUN 0 真实容量 C

C 决定：Android 可用上限、`ARMADA_ROOT` 能分到多少、装机是否可行。

三种获取途径：

| 途径 | 可行性 |
| --- | --- |
| 9008 读设备 GPT 的 `last_usable_lba` | ✅ **首选**。Android 启动后 GPT 已被重写为真实容量，直接读出来 |
| 9008 `getstorageinfo` / `emmcdl -info` | ✅ 备选，直接报 UFS 容量 |
| 离线推断 | ❌ 出厂 GPT 只覆盖 10.25 GiB，推不出真实容量 |

这也是 9008 采集清单里**第一优先级**项的原因——不是「发现分区布局」
（那个已有出厂基线），而是「拿到真实容量」。

## 6. 待办（进入 `boot-model-split`）

1. **裁决 §3.1 的方案 A / B**（阻塞 boot.img 制作）。
2. 把 `ExistingTarget` 的 128 GiB 校验改为按实际布局/型号参数化。
3. 给 `layout()` 加 userdata 空区间防护（结论 3c）。
4. 确认 elish 走 fresh install（`--userdata-gib`）还是 existing 路径，
   以及 ARMADA_BOOT 起点是否需要 1 MiB 对齐以外的约束。
5. 拿到 LUN 0 真实容量 C 之后回填本文 §4 的容量算式，并确定 elish 的
   `android_min_gib` / `android_max_gib`。
6. 复核 `armada-kshim-sync` 只写 `boot_a` 的行为在 elish 上是否成立
   （它假定 `boot_a` 是 BLS 条目入口，需确认 elish 的 ABL 启动语义一致）。

### 已完成的离线准备

- [x] 出厂 GPT 基线（`data/gpt-lun{0..5}.json`）
- [x] GPT 解析与差异工具（`tools/parse_gpt.py`、`tools/gpt_diff.py`）
- [x] 9008 只读采集方案与脚本（`docs/EDL9008-READONLY-COLLECTION.md`）
- [ ] LUN 0 真实容量 C —— **待设备接入**
