#!/bin/sh
# SPDX-License-Identifier: MIT
#
# build-initramfs.sh -- 在 ARM64 容器里为 elish 生成"正式安装用"的 initramfs。
#
#   sh build-initramfs.sh --root <root 树> [--modules <模块目录>] [--out <initramfs.img>]
#   sh build-initramfs.sh --print-command ...      # 只打印命令，不执行
#
# 为什么必须用容器：initramfs 里的 systemd / udev / modprobe 都得是 aarch64。
# 本机（x86_64）的 dracut 没有 ostree 模块，而且生成出来也是 x86 的东西。
# 仓库根 AGENTS.md 第 6 节记着同样的结论：dracut 必须在 ARM64 Fedora 容器里跑，
# 宿主的 qemu-user-static 只是让容器里的 arm64 二进制能跑起来而已。
#
# 做法：root 树本身就是一套完整的 arm64 Fedora（自带 dracut、ostree 模块、
# armada-splash 模块和固件），所以容器里只需要把 root 树挂进 /sysroot，
# chroot 进去跑 dracut —— 和仓库自己的镜像构建（build_files/55-generate-initramfs.sh）
# 在容器里跑 dracut 的方式一致。
#
# 依赖：podman（或 docker）+ qemu-user-static + 已注册的 qemu-aarch64 binfmt。
# 见 README.md 的"需要 ARM64 容器/qemu 的步骤"。
set -eu

ROOT_TREE=""
MODULES_DIR=""
OUT=""
IMAGE="fedora:latest"
PRINT_ONLY=0
EXTRA_ARGS=""

say() { printf '== %s\n' "$*"; }
warn() { printf 'WARNING: %s\n' "$*" >&2; }
die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

usage() {
	sed -n '3,/^set -eu/p' "$0" | sed 's/^# \{0,1\}//; /^set -eu$/d'
	cat <<'EOF'

选项：
  --root DIR            elish 的 root 树（build-rootfs.sh 的产物），必需
  --modules DIR         内核模块目录（默认 <root>/usr/lib/modules/<ver>）
  --out FILE            输出的 initramfs（默认 <root>/usr/lib/modules/<ver>/initramfs.img）
  --image NAME          容器镜像（默认 fedora:latest）
  --extra-args "..."    追加给 dracut 的参数
  --print-command       只打印命令，不执行
  -h, --help            本帮助
EOF
}

while [ $# -gt 0 ]; do
	case $1 in
	-h | --help)
		usage
		exit 0
		;;
	--root)
		ROOT_TREE=$2
		shift 2
		;;
	--modules)
		MODULES_DIR=$2
		shift 2
		;;
	--out)
		OUT=$2
		shift 2
		;;
	--image)
		IMAGE=$2
		shift 2
		;;
	--extra-args)
		EXTRA_ARGS=$2
		shift 2
		;;
	--print-command)
		PRINT_ONLY=1
		shift
		;;
	*)
		die "unknown argument: $1 (see --help)"
		;;
	esac
done

[ -n "$ROOT_TREE" ] || die "--root is required (see --help)"
[ -d "$ROOT_TREE" ] || die "root tree not found: $ROOT_TREE"
[ -x "$ROOT_TREE/usr/bin/dracut" ] ||
	die "$ROOT_TREE/usr/bin/dracut missing -- the root tree must be a complete arm64 system"

if [ -z "$MODULES_DIR" ]; then
	for d in "$ROOT_TREE"/usr/lib/modules/*; do
		if [ -d "$d" ]; then
			MODULES_DIR=$d
		fi
	done
fi
[ -n "$MODULES_DIR" ] || die "no kernel modules in $ROOT_TREE/usr/lib/modules"
KVER=$(basename "$MODULES_DIR")
[ -f "$MODULES_DIR/vmlinuz" ] || die "$MODULES_DIR has no vmlinuz"
[ -n "$OUT" ] || OUT="$ROOT_TREE/usr/lib/modules/$KVER/initramfs.img"

# 与 build_files/55-generate-initramfs.sh 同一套参数：
#   --no-hostonly        通用 initramfs（不绑主机）
#   --xz                 zstd 默认压缩超出 96 MiB 的 boot 分区预算，XZ 更小
#   --no-early-microcode arm64 没有 x86 微码
#   --add ostree         这颗 SoC 的 root 是 btrfs + OSTree 部署
#   --add armada-splash  开机的 splash
#   --add armada-ostree-fallback
#   --omit ...           没有支持的 network-root / 虚拟机 / LVM / FIPS 路径
OMIT="network-manager network net-lib kernel-network-modules nfs cifs qemu qemu-net virtiofs lvm mdraid nvdimm fips fips-crypto-policies clevis clevis-pin-file clevis-pin-null clevis-pin-sss clevis-pin-tang clevis-pin-tpm2 fido2 pkcs11 tpm2-tss systemd-pcrphase walinuxagent"

DRACUT_CMD="dracut --force --no-hostonly --reproducible --xz --no-early-microcode --kver $KVER --add ostree --add armada-splash --add armada-ostree-fallback --omit '$OMIT' $EXTRA_ARGS /usr/lib/modules/$KVER/initramfs.img $KVER"

# 容器里执行的脚本：挂好 /proc /sys /dev，chroot 进 root 树跑 dracut
INNER="set -eu
mkdir -p /sysroot/proc /sysroot/sys /sysroot/dev
mountpoint -q /sysroot/proc || mount -t proc proc /sysroot/proc
mountpoint -q /sysroot/sys || mount -t sysfs sysfs /sysroot/sys
mountpoint -q /sysroot/dev || mount --bind /dev /sysroot/dev
chroot /sysroot /usr/bin/env -i HOME=/root TERM=xterm LANG=C.UTF-8 PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin /bin/bash -c \"$DRACUT_CMD\"
"

PODMAN_CMD="podman run --rm --platform linux/arm64 --user root -v '$ROOT_TREE:/sysroot' '$IMAGE' /bin/bash -c \"$INNER\""

say "root tree : $ROOT_TREE"
say "kernel    : $KVER ($MODULES_DIR)"
say "output    : $OUT"
say ""
say "容器命令："
printf '%s\n' "$PODMAN_CMD"
say ""
say "容器里的 dracut 命令："
printf '%s\n' "$DRACUT_CMD"

if [ "$PRINT_ONLY" = 1 ]; then
	say "--print-command：不执行"
	exit 0
fi

command -v podman >/dev/null 2>&1 || command -v docker >/dev/null 2>&1 ||
	die "neither podman nor docker found"

# binfmt：arm64 容器要靠 qemu-aarch64 才能跑起来
if [ ! -e /proc/sys/fs/binfmt_misc/qemu-aarch64 ]; then
	warn "qemu-aarch64 is not registered in /proc/sys/fs/binfmt_misc"
	warn "install it first: sudo pacman -S qemu-user-static qemu-user-static-binfmt"
	warn "  (or: sudo mount -t binfmt_misc binfmt_misc /proc/sys/fs/binfmt_misc && \\"
	warn "   sudo systemctl restart systemd-binfmt)"
fi

say "在 ARM64 容器里跑 dracut（qemu 模拟下要 8-15 分钟，耐心等）"
if command -v podman >/dev/null 2>&1; then
	eval "$PODMAN_CMD"
else
	eval "${PODMAN_CMD%%podman *}docker ${PODMAN_CMD#*podman }"
fi

[ -f "$OUT" ] || die "dracut did not produce $OUT"
say "initramfs: $OUT ($(stat -c %s "$OUT") bytes)"

# 自检：这不是 x86 构建机上的 early-microcode cpio
if command -v lsinitrd >/dev/null 2>&1; then
	if lsinitrd "$OUT" 2>/dev/null | grep -q 'kernel/x86/microcode'; then
		die "$OUT looks like an x86 early-microcode cpio, not an arm64 initramfs"
	fi
	for f in usr/lib/systemd/system/armada-splash-initrd.service \
		usr/libexec/armada/armada-splash \
		usr/libexec/armada/device-env \
		usr/lib/ostree/ostree-prepare-root; do
		lsinitrd "$OUT" 2>/dev/null | grep -q "$f" ||
			warn "$f is missing from the initramfs"
	done
else
	warn "lsinitrd not found -- skipped the content check"
fi
say "done"
