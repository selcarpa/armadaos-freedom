# elish 9008 只读采集规划（**已判定为不可行，仅保留档案**）

> ## ⚠️ 2026-12-28：本文的采集方案已确认走不通
>
> 2026-12-23 实机连接验证 + 2026-12-28 离线根因定位，结论：
>
> **9008/EDL 无法用于本项目的只读采集。**
>
> - 阻塞点：设备端 Firehose programmer 要求在认证前完成
>   **RSA-2048 PKCS#1 v1.5 签名握手**
>   （`<sig TargetName="sig" size_in_bytes="256" verbose="1"/>` + 256 字节裸签名），
>   签名对象是 loader 内部生成的一次性随机数。**私钥由小米服务端签发**，
>   无 token 即不可达。
> - 证据：`strings images/prog_ufs_firehose_sm8250_ddr_5.elf` 含该错误串及
>   `Sig tag random number generation failed`、`Get signature size failed`、
>   `Cannot Read Raw Data Of Signature`、`EDL Authenticated`、
>   `Signature Verification Failed` 等。
> - `qdl` 与 `emmcdl` **均不支持** `<sig>` / nop 认证握手（已逐一核对源码）。
> - 两个 programmer 的可打印字符串**完全相同** → **换 programmer 无用**；
>   `ddr_5` 只是 SM8250 的构建标签，不是 DDR 选择。
> - 这**不是** qdl 的 VIP（Verified Image Program）机制，VIP 报错串完全不同。
>
> **实际生效的采集方案**见 [`READONLY-COLLECTION-PLAN.md`](READONLY-COLLECTION-PLAN.md)：
> adb 读 `/sys/block/sda/size`（首选）→ `fastboot boot` 本仓库 Linux 后读 sysfs（次选）
> → `fastboot getvar`（再次）。EDL 路线仅在你持有小米 token 时才重提。
>
> **本文以下内容仅作为离线真值档案保留**（出厂 GPT 基线、采集清单的推导思路），
> **不要按 §1/§2 的命令序列去连设备。**
>
> ---
>
> 用途：为 M6 阶段 3（装机 + OTA）采集设备侧权威信息。
> **铁律：本次连接全程只读。不擦除、不写入、不改分区、不重置、不写 IMEI。**

## 0. 为什么曾考虑用 9008

> ⚠️ 以下论证的前提（9008 只读能力可用）已被上文推翻。

elish 没有 EDL **写入**通道的价值（写入会砖机），但 9008 的**只读**能力原本被认为正好补齐
阶段 3 缺的三块信息：

| 缺口 | 为什么 9008 能补 |
| --- | --- |
| 设备**真实** GPT（出厂 `partition.xml` 之外的现状） | 安装器要按真实分区布局改 LUN 0，必须先看到真表 |
| 运行时设备树（XBL 实际交给 kShim 的那棵） | kShim 靠 DT 的 `model` 含 "elish" 判定板型；这棵 DT 在设备上，不在固件包里 |
| UFS 硬件描述符（容量/LUN/块大小） | 决定安装器的扇区算术与容量校验 |

## 0.1 已有离线真值（2026-12 补录）

在准备 9008 采集的过程中，**原厂固件包本身就带了出厂 GPT 的完整副本**，
已离线解析并固化（见 `devices/xiaomi-elish/data/gpt-lun{0..5}.json`）：

| 文件 | 内容 |
| --- | --- |
| `images/gpt_both<LUN>.bin` | 出厂 GPT 主表 + 备份表（45056 字节） |
| `images/gpt_main<LUN>.bin` | 仅 GPT 头（24576 字节） |
| `images/gpt_backup<LUN>.bin` | 仅备份表 |
| `images/gpt_empty<LUN>.bin` | 空 GPT（供 QFIL 生成） |

解析工具：`devices/xiaomi-elish/tools/parse_gpt.py`（支持 `--json` / `--compare`）。

**已交叉验证**：解析出的 `boot_a` 起始 LBA = 145030，与原厂
`rawprogram4.xml` 中 `<program label="boot_a" start_sector="145030">` **完全一致**。

### 出厂 GPT 摘要（扇区 = 4096 字节）

| LUN | 用途 | GPT 容量 | 分区数 |
| --- | --- | --- | --- |
| 0 | HLOS（Android） | 10.250 GiB | 34 |
| 1 | xbl_a / xbl_config_a | 8.5 MiB | 3 |
| 2 | xbl_b / xbl_config_b | 8.5 MiB | 3 |
| 3 | cdt / ddr / mdmddr | 3.25 MiB | 5 |
| 4 | 固件（boot / vendor_boot / dtbo …） | 2.005 GiB | 66 |
| 5 | modemst / fsg / mdm efs | 32 MiB | 11 |

### 由此确定的四条事实

1. **`userdata` 在出厂 GPT 里是空分区**（LBA 2686976..2686975，size = 0）。
   `partition.xml` 里的 `size_in_kb=12582912`（12 GiB）是**目标值**，靠
   `GROW_LAST_PARTITION_TO_FILL_DISK=true` 在首次启动时落实。装机时**不能**
   按 GPT 里的 0 字节判断，也不能假设它已经是 12 GiB。
2. **六个 LUN 的可用区全部占满，无空闲段**。LUN0 的 12 GiB 缺口全部来自
   `userdata` 的动态增长；LUN4 完全没有扩展空间。
3. **`ARMADA_BOOT`（1 GiB）不能落在 LUN4**——LUN4 总共才 2.005 GiB 且已占满。
   可行位置只有 LUN0 内 `userdata` 尚未增长出来的部分，或复用 `super`。
   **这是装机方案的关键约束，需在 boot-model-split 阶段定案。**
4. **`boot_a` / `boot_b` 各 192 MiB**（LBA 145030..194181 / 393654..442805，
   均在 LUN4），与 `partition.xml` 一致。Android 保留策略在容量上成立。

### 9008 采集清单因此重新排序

原来担心「设备真实 GPT 未知」，现在有了出厂基线，9008 的价值从
**发现布局** 变成 **验证设备是否仍是出厂布局**（刷过机 / 被 OTA 改过 /
 bootloader 解锁后重建过 GPT 的设备会偏离）。因此：

- **仍然必读**：6 个 LUN 的 GPT（与出厂 JSON 对比 `--compare`）
- **升为最高价值**：设备上 `boot_a` 的 sha256 —— 确认 Android 保留基线
- **降级**：`devcfg_a` / `dtbo_a` / `vendor_boot_a`（原厂副本已在手，读取只为
  确认设备未改动，优先级最低）
- **新增**：`gpt_empty` / `gpt_backup` 的设备侧对应物，用于判断 GPT 是否被重建

### ★ 首要目标：LUN 0 的真实容量

离线分析（见 `INSTALLER-ELISH-ADAPTATION.md` §5）确认：**唯一的关键未知量
是 LUN 0 的真实容量 C**。

出厂 GPT 的 `last_usable_lba` 只覆盖 10.250 GiB —— 那是**种子表**，
因为 `userdata` 是 grow-to-fill 分区，Android 首次启动会重写 GPT 把
userdata 撑满整个 LUN 0。真实容量决定了：

```
10.25 GiB + Android(N GiB) + 512 MiB + 1 GiB + 32 GiB ≤ C
→ N ≤ C - 43.75 GiB
```

C 定了，elish 的 Android 容量上限立刻可算，装机是否可行也就定了。

**读法**（三选一，按可靠性排序）：

| # | 方法 | 说明 |
| --- | --- | --- |
| 1 | 读设备 LUN 0 的 GPT 头 | Android 启动后 GPT 已被重写为真实容量，`last_usable_lba` 就是答案 |
| 2 | `emmcdl -info` | 直接报 UFS 容量与 LUN 描述符 |
| 3 | `qdl chipinfo` | 补充器件信息 |

方法 1 已被采集脚本覆盖（`elish-read-gpt.xml` 读 LUN 0 的 LBA 0..33，
含 GPT 头）；`gpt_diff.py` 会自动比对出厂基线并报出容量差异。

### 采集脚本的输出解读

`elish-edl-readonly-collect.sh` 会自动做出厂 vs 设备的 GPT 对比。
预期看到的差异：

```
LUN0 设备 vs 出厂
  userdata                 出厂 2686976..2686975   设备 2686976..58xxxxx
  last_usable_lba: 出厂 2686975   设备 58xxxxx
  容量: 出厂 11005853696 字节   设备 <真实容量>
```

**这个差异是正常的、也是我们要的**——它正是 LUN 0 真实容量的读数。
若显示「分区表与出厂完全一致」，说明该设备从未启动过 Android，
userdata 还没增长，此时 C 仍然未知，需要另想办法。

## 1. 工具与前置

本机（Arch）已装：

- `qdl` — 有 `<read-xml>`、`sha256 <addr>`、`chipinfo`，**且支持物理分区号（多 LUN）**
- `emmcdl` — 有 `-gpt`（转储 GPT）、`-d <分区名>`（转储分区）、`-info`

需要的 programmer（固件包内已有，无需下载）：

| 文件 | 用途 |
| --- | --- |
| `images/prog_ufs_firehose_sm8250_ddr_5.elf` | **UFS firehose programmer**（elish 是 SM8250 UFS） |
| `images/prog_firehose_lite.elf` | 备选 lite programmer |

## 2. 只读命令清单（按顺序执行）

### 步骤 1：识别与握手（只读）

```sh
# 1a. 枚举 9008 设备
qdl list

# 1b. 芯片/器件识别（只读）
qdl chipinfo
emmcdl -p <port> -info
```

**预期**：确认 `Qualcomm SM8250`、UFS 厂商与容量、LUN 数量。

### 步骤 2：真实 GPT（只读）★ 最高价值

```sh
# 2a. emmcdl 直接转储 GPT（只读，不写）
emmcdl -p <port> -gpt > gpt-raw.txt

# 2b. qdl 读取 LUN 0 的 GPT 结构
#     read-xml 只含 <read> 指令，见 elish-read-gpt.xml
qdl -s ufs -S <serial> prog_ufs_firehose_sm8250_ddr_5.elf elish-read-gpt.xml
```

**为什么要 6 个 LUN 都读**：安装器只在 LUN 0 上动手，但要确认 LUN 4 的
`boot_a`/`boot_b` 状态（Android 保留策略），以及 userdata 之后是否有空闲区。

### 步骤 3：关键分区内容（只读）

| 分区 | LUN | 为什么读 | 读多少 |
| --- | --- | --- | --- |
| `boot_a` | 4 | **Android 保留形态**的基线：现状 sha256、是否已被改过 | 整分区 192 MiB（可后取 sha256） |
| `boot_b` | 4 | 同上，确认双槽一致 | 整分区 192 MiB |
| `vbmeta_a` / `vbmeta_system_a` | 4 | AospPreserved 策略要确认原样保留 | 整分区 |
| `devcfg_a` | 4 | 设备配置（决定哪些分区启用） | 整分区 256 KiB |
| `dtbo_a` | 4 | **运行时 DT overlay**，可能与固件包不同 | 整分区 32 MiB |
| `vendor_boot_a` | 4 | 内含厂商 DT | 整分区 96 MiB |
| `userdata` | 0 | 装机后要缩容它，先看现状（前 64 MiB 足够判断文件系统） | 前 64 MiB |
| `cust` | 0 | 确认内容性质 | 前 64 MiB |

> **只读原则**：用 `read` / `-d` 转储，绝不用 `-b`（写 GPT）、`-e`（擦除）、
> `-x`（刷写）、`-wimei`（写 IMEI）、`-SetActivePartition`（改活动分区）。

### 步骤 4：只读校验和（不落地全量数据）

```sh
# qdl 的 getsha256digest：不读出内容，只取摘要
qdl -s ufs -S <serial> prog_ufs_firehose_sm8250_ddr_5.elf sha256 boot_a
qdl -s ufs -S <serial> prog_ufs_firehose_sm8250_ddr_5.elf sha256 boot_b
```

**用途**：与固件包里的 `boot.img`（sha `336f36fe…`）比对，一眼看出设备上的
boot_a 是否还是原厂状态——**这是 Android 保留策略能否成立的第一手证据**。

## 3. 采集结果怎么用

| 采集物 | 喂给哪个任务 |
| --- | --- |
| 真实 GPT（6 LUN） | `installer-elish`：分区发现逻辑的离线真值 |
| `boot_a` sha256 | `boot-model-split`：确认 boot.img 写入后 Android 仍可启动 |
| `devcfg_a` | `installer-elish`：哪些分区被启用 |
| `dtbo_a` / `vendor_boot_a` | `ufs-profile`：运行时 DT 的 SID 与 SMMU 拓扑 |
| `chipinfo` / `-info` | `installer-elish`：扇区大小、LUN 数、容量校验 |

## 4. 明确不做的事

| 不做 | 原因 |
| --- | --- |
| 任何 `write` / `program` / `patch` / `erase` | 用户明令只读；且 elish 无 EDL 救砖通道 |
| `-SetActivePartition` | 改活动槽 = 状态变更 |
| `-wimei` | 写 IMEI，纯破坏性 |
| `-r` / `reset` | 重置设备 = 状态变更 |
| `fastboot flashing` | 会写分区 |
| 刷任何自制 boot.img | 那是阶段 3 之后的动作，且需要解锁 bootloader |

## 5. 风险提示

- **加载 firehose programmer 本身**是往设备 RAM 里加载代码（不改闪存），但它
  属于"让设备进入可编程状态"。用 `emmcdl` 时务必加 `-SkipWrite -SkipStorageInit`。
- firehose programmer 的 `configure` 阶段可能对 UFS 做初始化（写 vendor
  配置）。**建议先用 `qdl`**：qdl 的 `read`/`sha256` 路径不触发存储初始化，
  且支持 `--dry-run` 先验演。
- 整个采集过程**不要给设备断电**，直到确认 qdl 正常退出。
