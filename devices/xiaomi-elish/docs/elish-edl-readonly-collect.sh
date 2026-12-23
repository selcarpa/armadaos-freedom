#!/usr/bin/env bash
# elish 9008 只读采集脚本
#
# 铁律：全程只读。本脚本不含任何 write / program / patch / erase /
#       setactivepartition / wimei / reset 调用。
#
# 用法：
#   ./elish-edl-readonly-collect.sh <port> [serial]
# 例：
#   ./elish-edl-readonly-collect.sh /dev/ttyUSB0
#   ./elish-edl-readonly-collect.sh /dev/ttyUSB0 0AA94EFD
#
# 输出目录：./edl-collect-<日期>/
#
set -euo pipefail

PORT="${1:-}"
SERIAL="${2:-}"

if [ -z "$PORT" ]; then
    echo "用法: $0 <port> [serial]" >&2
    echo "端口用 'ls /dev/ttyUSB*' 确认。" >&2
    exit 2
fi

# programmer 取自原厂固件包
FW="${ELISH_FW_DIR:-$HOME/Downloads/elish_images_OS1.0.2.0.TKYCNXM_13.0/images}"
PROG_UFS="$FW/prog_ufs_firehose_sm8250_ddr_5.elf"
PROG_LITE="$FW/prog_firehose_lite.elf"

for p in "$PROG_UFS" "$PROG_LITE"; do
    [ -r "$p" ] || { echo "找不到 programmer: $p" >&2; exit 2; }
done

OUT="edl-collect-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$OUT"
cd "$OUT"

HERE="$(cd "$(dirname "$0")" && pwd)"
TOOLS="$HERE/../tools"
DATA="$HERE/../data"

qdl_args=(-s ufs)
[ -n "$SERIAL" ] && qdl_args+=(-S "$SERIAL")

log() { printf '\n=== %s\n' "$*"; }

# ---------------------------------------------------------------- 步骤 1
log "步骤 1/4：设备枚举与识别（只读）"
{
    echo "### qdl list"
    qdl list
    echo
    echo "### qdl chipinfo"
    qdl chipinfo
    echo
    echo "### emmcdl -info"
    # -info 只读取硬件信息；不加任何编程器参数，不进可编程状态。
    timeout 60 emmcdl -p "$PORT" -info
} 2>&1 | tee step1-info.txt || true

# ---------------------------------------------------------------- 步骤 2
log "步骤 2/4：GPT（只读）"
{
    echo "### emmcdl -gpt（转储 GPT，不写）"
    timeout 120 emmcdl -p "$PORT" -gpt
} 2>&1 | tee step2-gpt.txt || true

log "步骤 2b/4：qdl read-xml 读 LUN0 GPT 主表（先 dry-run 验演）"
DRY="--dry-run"
echo "### 预演（不接触设备）"
qdl "${qdl_args[@]}" "$DRY" "$PROG_UFS" \
    "$HERE/elish-read-gpt.xml" 2>&1 | tee step2-dryrun.txt || true

echo "### 实际读取"
qdl "${qdl_args[@]}" "$PROG_UFS" \
    "$HERE/elish-read-gpt.xml" 2>&1 | tee step2-read.txt || true

# 与出厂 GPT 基线对比（基线在 devices/xiaomi-elish/data/gpt-lun*.json）
for l in 0 1 2 3 4 5; do
    [ -r "gpt-lun$l-primary.bin" ] || continue
    python3 "$TOOLS/parse_gpt.py" "gpt-lun$l-primary.bin" \
        --json > "gpt-lun$l-device.json" 2>/dev/null || continue
    [ -r "$DATA/gpt-lun$l.json" ] || continue
    echo "### LUN$l 设备 vs 出厂"
    python3 "$TOOLS/gpt_diff.py" \
        "$DATA/gpt-lun$l.json" "gpt-lun$l-device.json" \
        2>&1 | tee "gpt-lun$l-diff.txt" || true
done

# ---------------------------------------------------------------- 步骤 3
log "步骤 3/4：关键分区只读校验和（getsha256digest，不落地数据）"
for part in boot_a boot_b; do
    echo "### sha256 $part"
    qdl "${qdl_args[@]}" "$PROG_UFS" sha256 "$part" 2>&1 \
        | tee "step3-sha256-${part}.txt" || true
done

log "步骤 3b/4：其余关键分区 sha256"
for part in vbmeta_a vbmeta_system_a devcfg_a dtbo_a vendor_boot_a; do
    echo "### sha256 $part"
    qdl "${qdl_args[@]}" "$PROG_UFS" sha256 "$part" 2>&1 \
        | tee "step3-sha256-${part}.txt" || true
done

# ---------------------------------------------------------------- 步骤 4
log "步骤 4/4：产物清单"
ls -la
echo
echo "采集目录：$(pwd)"
echo "请把整个目录打包回传给 lead。"
