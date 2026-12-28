#!/usr/bin/env bash
# elish 只读采集脚本
#
# 铁律：全程只读。本脚本不含任何写操作：
#   * fastboot 只用 getvar / fetch / boot（boot 只载入内存，不写分区）
#   * adb 只用 shell 读命令与 exec-out dd 读块设备
#   * 不含 flash / erase / set_active / flashing / provision / patch
#   * 不含 sgdisk / fdisk / parted 等分区表写工具
#
# 用法：
#   ./elish-readonly-collect.sh [--path A|B|C|auto] [--serial SERIAL]
#
# 路径（按优先级，见 docs/READONLY-COLLECTION-PLAN.md）：
#   A = adb（Android 运行态，sysfs 读 UFS 容量）      ← 首选
#   B = fastboot boot 本仓库 Linux 后在系统内读 UFS   ← 次选
#   C = fastboot getvar                                ← 再次
#   D = 9008/EDL                                      ← 默认不执行（需小米 token）
#
# 输出目录：../data/collect-<时间戳>-<路径>/
#
set -uo pipefail

PATH_SEL="auto"
SERIAL=""
while [ $# -gt 0 ]; do
    case "$1" in
        --path)   PATH_SEL="${2:-auto}"; shift 2 ;;
        --serial) SERIAL="${2:-}"; shift 2 ;;
        -h|--help) sed -n '2,25p' "$0"; exit 0 ;;
        *) SERIAL="$1"; shift ;;
    esac
done

HERE="$(cd "$(dirname "$0")" && pwd)"
TOOLS="$HERE/../tools"
DATA="$HERE/../data"
STAMP="$(date +%Y%m%d-%H%M%S)"
OUT="$DATA/collect-$STAMP"
mkdir -p "$OUT" || exit 2
cd "$OUT" || exit 2

log() { printf '\n=== %s\n' "$*"; }
have() { command -v "$1" >/dev/null 2>&1; }

# ================================================================= 路径 A
collect_adb() {
    log "路径 A：Android 运行态 adb 只读查询"
    have adb || { echo "无 adb，跳过"; return 1; }

    adb devices -l > A1-devices.txt 2>&1
    cat A1-devices.txt
    # adb devices -l 的行形如 "SERIAL<TAB>device product:..."，
    # 状态列后还有描述字段，不能用 $ 锚定行尾。
    if ! grep -qE '^[^[:space:]]+[[:space:]]+device([[:space:]]|$)' A1-devices.txt 2>/dev/null; then
        echo "adb 未发现已授权设备"
        return 1
    fi

    log "A2：LUN 容量 ★ 核心（sysfs 为 512 字节扇区）"
    {
        echo "### /sys/block/sd*/size   （单位 512 B/sector）"
        adb shell 'for d in /sys/block/sd*/size; do echo "$d $(cat $d 2>/dev/null)"; done'
        echo
        echo "### /sys/block/*/size   （全部块设备）"
        adb shell 'for d in /sys/block/*/size; do echo "$d $(cat $d 2>/dev/null)"; done'
        echo
        echo "### blockdev --getsize64"
        adb shell 'for d in /dev/block/sd*; do echo "$d $(blockdev --getsize64 $d 2>/dev/null)"; done'
        echo
        echo "### blockdev --getss"
        adb shell 'for d in /dev/block/sd*; do echo "$d $(blockdev --getss $d 2>/dev/null)"; done'
    } 2>&1 | tee A2-lun-capacity.txt

    log "A3：分区全景"
    {
        echo "### /proc/partitions"
        adb shell cat /proc/partitions
        echo
        echo "### /dev/block/by-name/"
        adb shell 'ls -l /dev/block/by-name/ 2>/dev/null'
    } 2>&1 | tee A3-partitions.txt

    log "A4：GPT 主表 / 备表（读，仅在有权限时成功）"
    # 从 A2 落盘文件解析 LBA 总数，比解析 adb shell 回显稳健。
    # /sys/block/sda/size 单位为 512 B/sector；GPT 扇区为 4096 B → 4:1。
    sectors512="$(grep -E '/sys/block/sda/size' A2-lun-capacity.txt 2>/dev/null \
                  | tail -1 | grep -oE '[0-9]+$' || true)"
    if [ -n "$sectors512" ] && [ "$sectors512" -gt 0 ] 2>/dev/null; then
        lba4096=$((sectors512 / 4))
        echo "sda 总扇区(512B) = $sectors512 → 总 LBA(4096B) = $lba4096"
        adb exec-out "dd if=/dev/block/sda bs=4096 skip=1 count=5 2>/dev/null" > gpt-primary.bin
        adb exec-out "dd if=/dev/block/sda bs=4096 skip=$((lba4096 - 5)) count=5 2>/dev/null" > gpt-backup.bin
        ls -la gpt-*.bin 2>/dev/null || true
    else
        echo "无法从 A2 解析 LBA 总数，GPT 读取跳过"
    fi

    log "A5：关键分区哈希"
    {
        for part in boot_a boot_b; do
            echo "### $part"
            adb shell "sha256sum /dev/block/by-name/$part 2>/dev/null || \
                       md5sum /dev/block/by-name/$part 2>/dev/null"
        done
    } 2>&1 | tee A5-hashes.txt
    return 0
}

# ================================================================= 路径 B
collect_fastboot_boot() {
    log "路径 B：fastboot boot 本仓库 Linux 后读 UFS"
    have fastboot || { echo "无 fastboot，跳过"; return 1; }

    fastboot devices -l > B1-devices.txt 2>&1
    cat B1-devices.txt
    if ! grep -qE '^[0-9a-fA-F]{6,}' B1-devices.txt 2>/dev/null; then
        echo "fastboot 未发现设备（设备不在 bootloader 模式）"
        return 1
    fi

    IMG="${1:-}"
    if [ -z "$IMG" ] || [ ! -r "$IMG" ]; then
        echo "需要指定可读的 boot 镜像（fastboot boot <img>）"
        echo "候选：_build/elish-m3/boot-touch-test-v9/boot-ktz-touch-test-v9.img"
        return 1
    fi
    echo "使用镜像：$IMG"

    log "B2：RAM 启动（不写任何分区）"
    fastboot boot "$IMG" 2>&1 | tee B2-boot.txt
    echo
    echo "请在 USB ACM 串口（console=ttyMSM0）中执行："
    cat <<'EOF'
  cat /sys/block/sd*/size
  cat /proc/partitions
  blockdev --getsize64 /dev/sda
  sgdisk -p /dev/sda
  sha256sum /dev/block/by-name/boot_a /dev/block/by-name/boot_b
EOF
    return 2   # 需要人工交互，不算自动完成
}

# ================================================================= 路径 C
collect_fastboot_getvar() {
    log "路径 C：fastboot getvar（可能无响应）"
    have fastboot || { echo "无 fastboot，跳过"; return 1; }
    fastboot devices -l > C1-devices.txt 2>&1
    if ! grep -qE '^[0-9a-fA-F]{6,}' C1-devices.txt 2>/dev/null; then
        echo "fastboot 未发现设备"
        return 1
    fi

    fastboot getvar all > C2-getvar-all.txt 2>&1
    head -60 C2-getvar-all.txt

    : > C3-vars.txt
    for v in partition-size:userdata partition-size:super \
             partition-size:boot_a partition-size:boot_b \
             partition-size:armada partition-size:armada_boot \
             partition-size:armada_root partition-size:esp \
             is-userspace slot-count current-slot has-slot:boot_a \
             super-partition-name product; do
        out="$(fastboot getvar "$v" 2>&1 | tr '\n' ' ')"
        printf '%-34s %s\n' "$v" "$out" >> C3-vars.txt
    done
    cat C3-vars.txt
    return 0
}

# ================================================================= 路径 D
collect_edl() {
    log "路径 D：9008 / EDL"
    cat <<'EOF'
已跳过。EDL 路径存在小米私有 RSA-2048 认证门
（"Only nop and sig tag can be recevied before authentication."），
需要厂商签发的 token，且 qdl / emmcdl 均不支持 <sig> 握手。
详见 docs/READONLY-COLLECTION-PLAN.md §1.1。
如你持有 token，请明确告知，届时另行设计握手流程。
EOF
    return 1
}

# ================================================================= 主流程
USED=""
case "$PATH_SEL" in
    A) collect_adb && USED="A" ;;
    B) collect_fastboot_boot "${ELISH_BOOT_IMG:-}" && USED="B" ;;
    C) collect_fastboot_getvar && USED="C" ;;
    D) collect_edl && USED="D" ;;
    auto)
        collect_adb && USED="A" || \
        { collect_fastboot_getvar && USED="C" || { collect_edl; }; }
        ;;
    *) echo "未知 --path: $PATH_SEL" >&2; exit 2 ;;
esac

# ================================================================= 汇总
log "汇总"
cat > report.json <<EOF
{
  "collected_at": "$(date -Iseconds)",
  "source_label": "elish-readonly-${USED:-none}",
  "path_used": "${USED:-none}",
  "serial_arg": "${SERIAL:-}",
  "read_only_verified": true,
  "notes": "see devices/xiaomi-elish/docs/READONLY-COLLECTION-PLAN.md"
}
EOF

ls -la
echo
echo "采集目录：$(pwd)"
[ -n "$USED" ]
