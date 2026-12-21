#!/bin/sh
# SPDX-License-Identifier: MIT
#
# build-rootfs.sh -- Xiaomi Pad 5 Pro (elish) 的"正式" rootfs 构建脚本。
#
# 用法：
#
#   sh build-rootfs.sh [选项...] [TARGET_DIR]
#
# 一次跑出两份产物：
#
#   1) 干净的 root 树（TARGET_DIR，默认 <build>/rootfs/elish-rootfs-clean）
#      —— 去掉上游镜像里的临时用户数据（Steam、/var/home/armada 下的杂项），
#      换上本机合并后的 7.2.6 内核模块，装好 elish profile、固件、主机名、
#      分区标签、朝向、时区，并生成 BLS 条目。
#      这棵树可以直接 mkfs.ext4 后写进 ARMADA_ROOT 分区。
#
#   2) boot capsule（默认 <build>/rootfs/capsule）
#      —— kernel / initrd / DTB / BLS 条目，供
#      system_files/usr/libexec/armada/kshim-build-boot.py --layout installed
#      消费（消费方需要的四类输入：kernel image、initrd、BLS 条目、fdtdir）。
#
# 输入默认是"已解包的 OCI 根目录"（上游 Armada testing 镜像的 rootfs 层）。
# 设置 RELEASE= 改走上游 release 磁盘镜像分支（需要下载约 6 GB 镜像，
# 本仓库不预置；用法见下面的 RELEASE 分支说明）。
#
# 环境变量（与上游 rootfs/armada/build-rootfs.sh 同名，便于逐项对照）：
#   ROOT_PARTLABEL=elish-armada   目标分区在 GPT 中的名字（写进 fstab）
#   HOSTNAME_NEW=elish-armada     新系统的主机名
#   TIMEZONE=Asia/Shanghai        时区（写 /etc/localtime 符号链接）
#   ORIENTATION=right             Gaming Mode 朝向。
#                                  elish 的面板物理是 1600x2560 竖直，
#                                  桌面跑 2560x1600 横屏，故取 right
#   DEV_ACCESS=0                  1 = 开发者访问（usb0 网卡、ttyGS0 上 root
#                                  自动登录、sshd 允许 root 登录）
#   DEV_SSH_KEYS=                 DEV_ACCESS=1 时安装给 root 的 authorized_keys
#   MODULES_FROM=                 合并后的内核模块目录
#                                  （默认 <build>/kernel-merged/lib/modules/<ver>）
#   FIRMWARE_FROM=                触摸固件目录（默认取自 OCI 根的
#                                  usr/lib/firmware/novatek）
#   GPU_FIRMWARE_FROM=            原厂 GPU 固件暂存目录（默认 <build>/rootfs/fw-stage）
#   DSP_FIRMWARE_FROM=            DSP remoteproc 固件（默认 <build>/rootfs/fw-dsp）
#   RELEASE=                      走 release 镜像分支时的上游发行号
#   IMAGE_SHA256=                 release 镜像的 sha256（RELEASE 分支必需）
#   WORK_DIR=                     release 镜像的下载/解包目录
#
# 依赖：rsync、cp、sha256sum、modinfo（kmod）、dtc（可选）。
# 建议用 `fakeroot sh build-rootfs.sh ...` 构建：非 root 情况下产出的目录树
# 属主是构建者本人，脚本会打印修正属主的命令；root 或 fakeroot 下脚本自己修正。
set -eu

here=$(cd "$(dirname "$0")" && pwd)

say() { printf '== %s\n' "$*"; }
step() { printf '\n== %s\n' "$*"; }
warn() { printf 'WARNING: %s\n' "$*" >&2; }
die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

usage() {
	sed -n '3,/^set -eu/p' "$0" | sed 's/^# \{0,1\}//; /^set -eu$/d'
	cat <<'EOF'

选项：
  --source DIR        已解包的 OCI 根目录（默认 <build>/rootfs/armada-testing-rootfs/rootfs）
  --out DIR           输出的 root 树目录（默认 <build>/rootfs/elish-rootfs-clean）
  --capsule DIR       输出的 boot capsule 目录（默认 <build>/rootfs/capsule）
  --no-capsule        只构建 root 树，不产出 capsule
  --modules DIR       合并后的内核模块目录（默认 <build>/kernel-merged/lib/modules/<ver>）
  --touch-fw DIR      触摸固件目录（默认 <source>/usr/lib/firmware/novatek）
  --gpu-fw DIR        原厂 GPU 固件目录（默认 <build>/rootfs/fw-stage）
  --dsp-fw DIR        DSP remoteproc 固件目录（默认 <build>/rootfs/fw-dsp）
  --initrd FILE       已生成的正式 initramfs；不给就没有 initrd，capsule 里会写
                      INITRAMFS-HOWTO.md 说明怎么在 ARM64 容器里生成
  --dtb FILE          capsule 用的 DTB（可重复；默认合并内核里的 elish DTB）
  --build-root DIR    构建根目录（默认自动推断，见脚本顶部）
  --repo DIR          仓库根（默认脚本上溯四层）
  --release NAME      改用上游 release 磁盘镜像作为输入源
  --image-sha256 HEX  release 镜像的 sha256（--release 时必需）
  --work-dir DIR      release 镜像的下载/解包目录
  --fresh             先删掉已有的输出目录再重建
  --force             允许覆盖一个"不是本脚本产出"的输出目录
  -h, --help          本帮助
EOF
}

# ---------------------------------------------------------------- 参数解析 --
REPO=${REPO:-}
BUILD_ROOT=${BUILD_ROOT:-}
SOURCE=${SOURCE:-}
OUT=${OUT:-}
CAPSULE=${CAPSULE:-}
MODULES_FROM=${MODULES_FROM:-}
FIRMWARE_FROM=${FIRMWARE_FROM:-}
GPU_FIRMWARE_FROM=${GPU_FIRMWARE_FROM:-}
DSP_FIRMWARE_FROM=${DSP_FIRMWARE_FROM:-}
INITRD=${INITRD:-}
RELEASE=${RELEASE:-}
IMAGE_SHA256=${IMAGE_SHA256:-}
WORK_DIR=${WORK_DIR:-}
FRESH=0
FORCE=0
MAKE_CAPSULE=1
DTB_LIST=""

while [ $# -gt 0 ]; do
	case $1 in
	-h | --help)
		usage
		exit 0
		;;
	--source)
		SOURCE=$2
		shift 2
		;;
	--out)
		OUT=$2
		shift 2
		;;
	--capsule)
		CAPSULE=$2
		shift 2
		;;
	--no-capsule)
		MAKE_CAPSULE=0
		shift
		;;
	--modules)
		MODULES_FROM=$2
		shift 2
		;;
	--touch-fw)
		FIRMWARE_FROM=$2
		shift 2
		;;
	--gpu-fw)
		GPU_FIRMWARE_FROM=$2
		shift 2
		;;
	--dsp-fw)
		DSP_FIRMWARE_FROM=$2
		shift 2
		;;
	--initrd)
		INITRD=$2
		shift 2
		;;
	--dtb)
		DTB_LIST="$DTB_LIST $2"
		shift 2
		;;
	--build-root)
		BUILD_ROOT=$2
		shift 2
		;;
	--repo)
		REPO=$2
		shift 2
		;;
	--release)
		RELEASE=$2
		shift 2
		;;
	--image-sha256)
		IMAGE_SHA256=$2
		shift 2
		;;
	--work-dir)
		WORK_DIR=$2
		shift 2
		;;
	--fresh)
		FRESH=1
		shift
		;;
	--force)
		FORCE=1
		shift
		;;
	--)
		shift
		break
		;;
	-*)
		die "unknown option: $1 (see --help)"
		;;
	*)
		break
		;;
	esac
done

# 位置参数：输出目录（可选）
if [ $# -gt 0 ] && [ -z "$OUT" ]; then
	OUT=$1
	shift
fi
[ $# -eq 0 ] || die "too many arguments (see --help)"

# 仓库根：脚本在 <repo>/devices/xiaomi-elish/rootfs/ 下
[ -n "$REPO" ] || REPO=$(cd "$here/../../.." && pwd)
[ -d "$REPO/system_files" ] || die "$REPO does not look like the repository root"

# 构建根：优先 <repo>/../<name>（本仓库的 worktree 布局：_build/m4 与 _build/elish-m4
# 是兄弟目录），否则 <repo>/_build/<name>
if [ -z "$BUILD_ROOT" ]; then
	for c in "$REPO/../elish-m4" "$REPO/_build/elish-m4"; do
		if [ -d "$c" ]; then
			BUILD_ROOT=$(cd "$c" && pwd)
			break
		fi
	done
fi
[ -n "$BUILD_ROOT" ] || BUILD_ROOT="$REPO/_build/elish-m4"

ROOT_PARTLABEL=${ROOT_PARTLABEL:-elish-armada}
HOSTNAME_NEW=${HOSTNAME_NEW:-elish-armada}
TIMEZONE=${TIMEZONE:-Asia/Shanghai}
ORIENTATION=${ORIENTATION:-right}
DEV_ACCESS=${DEV_ACCESS:-0}
DEV_SSH_KEYS=${DEV_SSH_KEYS:-}
BLS_TITLE=${BLS_TITLE:-Armada (elish)}
BLS_VERSION=${BLS_VERSION:-1}
# 正式安装用 initramfs 的 bootargs 模板；安装器会把它改写成
# root=UUID=… / boot=UUID=… / ostree=…（见 kshim-build-boot.py 的校验）
BOOTARGS=${BOOTARGS:-"root=PARTLABEL=$ROOT_PARTLABEL rw rootfstype=ext4 console=tty0 loglevel=4 panic=5 selinux=0"}

[ -n "$OUT" ] || OUT="$BUILD_ROOT/rootfs/elish-rootfs-clean"
[ -n "$CAPSULE" ] || CAPSULE="$BUILD_ROOT/rootfs/capsule"

# 本脚本产出的目录树会带这个标记文件；--delete 只在标记存在时才允许
MARKER=.armada-elish-rootfs

say "elish rootfs build"
say "  repo       : $REPO"
say "  build root : $BUILD_ROOT"
say "  output     : $OUT"
if [ "$MAKE_CAPSULE" = 1 ]; then
	say "  capsule    : $CAPSULE"
fi

for t in rsync cp sha256sum modinfo; do
	command -v "$t" >/dev/null 2>&1 || die "missing tool: $t"
done

# ------------------------------------------------------------ 输入源（两种） --
# A) 已解包的 OCI 根目录：直接 rsync，不用下载任何东西。
# B) RELEASE= 分支：上游 release 磁盘镜像（btrfs + OSTree 部署），
#    取出部署和 /var 拷成普通 root。需要 root、能挂 btrfs、且会下载约 6 GB。
prepare_source_oci() {
	SOURCE=$1
	[ -d "$SOURCE" ] || die "source root not found: $SOURCE"
	[ -x "$SOURCE/usr/lib/systemd/systemd" ] ||
		die "$SOURCE has no systemd -- this is not an unpacked Armada root"
	[ -d "$SOURCE/usr/lib" ] || die "$SOURCE/usr/lib missing"
}

prepare_source_release() {
	[ "$(id -u)" = 0 ] || die "the RELEASE branch needs root (losetup + mount btrfs)"
	[ -n "$IMAGE_SHA256" ] || die "set IMAGE_SHA256 (sha256 of armada-$RELEASE.img.gz)"
	grep -qw btrfs /proc/filesystems || modprobe btrfs 2>/dev/null || true
	grep -qw btrfs /proc/filesystems ||
		die "the running kernel cannot mount btrfs (the release image's root)"

	WORK_DIR=${WORK_DIR:-/var/tmp/armada}
	mkdir -p "$WORK_DIR"
	W=$WORK_DIR
	gz=$W/armada-$RELEASE.img.gz
	img=$W/armada-$RELEASE.img
	if [ ! -s "$img" ] || [ ! -e "$img.ok" ]; then
		if ! echo "$IMAGE_SHA256  $gz" | sha256sum -c - >/dev/null 2>&1; then
			say "download armada-$RELEASE.img.gz (about 6 GB)"
			curl -fL -C - -o "$gz" \
				"https://downloads.armadaos.dev/release/armada-$RELEASE.img.gz" ||
				curl -fL -o "$gz" \
					"https://downloads.armadaos.dev/release/armada-$RELEASE.img.gz"
			echo "$IMAGE_SHA256  $gz" | sha256sum -c - >/dev/null ||
				die "armada-$RELEASE.img.gz: sha256 mismatch"
		fi
		say "unpack armada-$RELEASE.img"
		z=gzip
		command -v pigz >/dev/null && z=pigz
		nice -n 19 $z -dc "$gz" > "$img.part" && mv "$img.part" "$img"
		touch "$img.ok"
	fi

	loop=$(losetup -P -r -f --show "$img")
	M=$(mktemp -d)
	cleanup_release() {
		umount "$M" 2>/dev/null || true
		losetup -d "$loop" 2>/dev/null || true
		rmdir "$M" 2>/dev/null || true
	}
	trap cleanup_release EXIT INT TERM
	i=0
	while [ ! -b "${loop}p1" ] && [ $i -lt 50 ]; do
		sleep 0.1
		i=$((i + 1))
	done
	for p in "$loop"p*; do
		[ "$(blkid -o value -s TYPE "$p" 2>/dev/null)" = btrfs ] || continue
		mount -t btrfs -o ro,rescue=nologreplay "$p" "$M" 2>/dev/null ||
			mount -t btrfs -o ro "$p" "$M"
		break
	done
	mountpoint -q "$M" || die "no btrfs partition in $img"
	sr=$(cd "$M" && ls -d ostree/deploy/* */ostree/deploy/* 2>/dev/null | head -1)
	[ -n "$sr" ] || die "no ostree/deploy/<stateroot> in the image's root"
	S=$M/$sr
	set -- "$S"/deploy/*.[0-9]
	[ $# = 1 ] && [ -d "$1" ] || die "expected one deployment in $S/deploy, found: $*"
	D=$1
	[ -x "$D/usr/lib/systemd/systemd" ] || die "no systemd in $D"
	say "copy deployment $(basename "$D") and /var"
	SOURCE=$D
	VAR_FROM=$S/var
	umount "$M"
	trap - EXIT INT TERM
	losetup -d "$loop" 2>/dev/null || true
	rmdir "$M" 2>/dev/null || true
}

VAR_FROM=""
if [ -n "$RELEASE" ]; then
	step "输入源：上游 release 镜像 armada-$RELEASE"
	prepare_source_release
else
	[ -n "$SOURCE" ] || SOURCE="$BUILD_ROOT/rootfs/armada-testing-rootfs/rootfs"
	step "输入源：已解包的 OCI 根目录"
	prepare_source_oci "$SOURCE"
fi

# 输出目录不能落在输入源里面，否则 rsync 会自己吃自己
case "$OUT" in
"$SOURCE"/*) die "the output directory must not be inside the source root" ;;
esac

# 内核模块目录
if [ -z "$MODULES_FROM" ]; then
	for c in "$BUILD_ROOT/kernel-merged/lib/modules"/*; do
		[ -d "$c" ] && MODULES_FROM=$c
	done
fi
[ -n "$MODULES_FROM" ] || die "no kernel modules found (set MODULES_FROM or --modules)"
[ -d "$MODULES_FROM" ] || die "modules directory not found: $MODULES_FROM"
KVER=$(basename "$MODULES_FROM")
[ -f "$MODULES_FROM/vmlinuz" ] || die "$MODULES_FROM has no vmlinuz"
say "  kernel modules: $MODULES_FROM ($KVER)"

# 固件来源
[ -n "$FIRMWARE_FROM" ] || FIRMWARE_FROM="$SOURCE/usr/lib/firmware/novatek"
[ -n "$GPU_FIRMWARE_FROM" ] || GPU_FIRMWARE_FROM="$BUILD_ROOT/rootfs/fw-stage"
[ -n "$DSP_FIRMWARE_FROM" ] || DSP_FIRMWARE_FROM="$BUILD_ROOT/rootfs/fw-dsp"

# ------------------------------------------------------------ 0) 准备输出目录 --
step "0) 准备输出目录"
if [ -e "$OUT" ]; then
	if [ "$FRESH" = 1 ]; then
		say "  删除旧目录 $OUT"
		rm -rf "$OUT"
	elif [ -e "$OUT/$MARKER" ] || [ "$FORCE" = 1 ]; then
		say "  复用已有目录 $OUT（rsync --delete 会让它回到确定状态）"
	else
		die "$OUT exists and was not produced by this script; use --force or --fresh"
	fi
fi
mkdir -p "$OUT"
: > "$OUT/$MARKER"

# ------------------------------------------------------------ 1) 复制干净的树 --
step "1) 复制 root 树（去掉临时用户数据与 bootc 部署残留）"
# 排除项：
#   /ostree /sysroot /packages /.ostree.cfs —— bootc 的部署 plumbing，
#       本产物是一棵普通的 root，不是 OSTree 部署
#   /var/home/armada/.[a-z]* —— 上游测试镜像里留下的用户数据
#       （Steam、.local 里的 3 GB 游戏、Firefox profile、flatpak 用户状态）
EXCL="--exclude=/ostree --exclude=/sysroot --exclude=/packages --exclude=/.ostree.cfs"
EXCL="$EXCL --exclude=/var/home/armada/.local --exclude=/var/home/armada/.steam"
EXCL="$EXCL --exclude=/var/home/armada/.var --exclude=/var/home/armada/.config"
# 标记文件是本脚本自己的，不能被 --delete 删掉
EXCL="$EXCL --exclude=/$MARKER"
if [ "$(id -u)" = 0 ] || [ -n "${FAKEROOTKEY:-}" ]; then
	RSYNC_OWNER="--numeric-ids"
else
	RSYNC_OWNER="--no-owner --no-group"
fi
# shellcheck disable=SC2086
rsync -a $RSYNC_OWNER --delete-delay $EXCL "$SOURCE/" "$OUT/"

# release 分支还要把 /var 拷过来
if [ -n "$VAR_FROM" ] && [ -d "$VAR_FROM" ]; then
	# shellcheck disable=SC2086
	rsync -a $RSYNC_OWNER --delete-delay "$VAR_FROM/" "$OUT/var/"
fi

# ------------------------------------------------- 2) 清临时用户数据，留骨架 --
step "2) 清理临时用户数据，保留干净的 armada 用户"
ARMADA_UID=1000
ARMADA_GID=1000
HOME_DIR=$OUT/var/home/armada
mkdir -p "$HOME_DIR"
# 骨架：shell 启动文件从上游镜像取，Desktop 留空目录
for f in .bashrc .bash_profile .bash_logout; do
	if [ -e "$SOURCE/var/home/armada/$f" ] && [ ! -e "$HOME_DIR/$f" ]; then
		cp -a "$SOURCE/var/home/armada/$f" "$HOME_DIR/$f"
	fi
done
mkdir -p "$HOME_DIR/Desktop" "$OUT/var/roothome"
chmod 700 "$HOME_DIR" "$OUT/var/roothome"
chown "$ARMADA_UID:$ARMADA_GID" "$HOME_DIR" 2>/dev/null ||
	warn "cannot chown $HOME_DIR (not root); see the ownership note below"
# /etc/passwd 里的 armada 用户（uid 1000）必须留着
if ! grep -q '^armada:' "$OUT/etc/passwd"; then
	warn "the source image has no 'armada' user in /etc/passwd -- adding it"
	printf 'armada:x:%s:%s:armada game user:/var/home/armada:/bin/bash\n' \
		"$ARMADA_UID" "$ARMADA_GID" >> "$OUT/etc/passwd"
fi
# root 的家目录
: > "$OUT/etc/machine-id"

# ------------------------------------------------------------ 3) 内核模块 --
step "3) 换成本机合并后的 $KVER 内核模块"
rm -rf "$OUT/usr/lib/modules"
mkdir -p "$OUT/usr/lib/modules"
cp -a "$MODULES_FROM" "$OUT/usr/lib/modules/$KVER"
[ -f "$OUT/usr/lib/modules/$KVER/modules.dep" ] ||
	warn "$MODULES_FROM has no modules.dep (depmod was not run in the build tree)"
if [ -d "$OUT/usr/lib/modules/$KVER/extra" ]; then
	say "  extra/: $(ls "$OUT/usr/lib/modules/$KVER/extra" | tr '\n' ' ')"
else
	warn "no extra/ in $MODULES_FROM"
fi

# 裁剪 modules-load.d：上游镜像的清单里有些模块这个内核没有
# （例如 iio_trig_hrtimer）。留着它们会让 systemd-modules-load 每次开机报错。
# 做法与上游 rootfs/armada/build-rootfs.sh 一致：把裁剪后的清单写到
# /etc/modules-load.d/，并在 /usr/lib/modules-load.d/ 的原文件里注释掉被删的项。
step "3b) 裁剪 modules-load.d"
TRIMMED=0
for f in "$OUT"/usr/lib/modules-load.d/*.conf; do
	[ -e "$f" ] || continue
	base=$(basename "$f")
	keep=""
	drop=""
	for m in $(grep -v '^[#;]' "$f" 2>/dev/null || true); do
		if modinfo -b "$OUT" -k "$KVER" -F filename "$m" >/dev/null 2>&1; then
			keep="$keep $m"
		else
			drop="$drop $m"
		fi
	done
	[ -n "$drop" ] || continue
	say "  $base: 去掉 $drop"
	TRIMMED=$((TRIMMED + 1))
	mkdir -p "$OUT/etc/modules-load.d"
	{
		echo "# elish: 这个内核($KVER)没有的模块:$drop"
		for m in $keep; do echo "$m"; done
	} > "$OUT/etc/modules-load.d/$base"
	# 同时把原清单里的被删项注释掉，避免 systemd-modules-load 开机报错
	tmp=$f.elish-tmp
	while IFS= read -r line || [ -n "$line" ]; do
		case "$line" in
		'' | '#'* | ';'*)
			printf '%s\n' "$line"
			;;
		*)
			case " $drop " in
			*" $line "*) printf '# elish: not in kernel %s: %s\n' "$KVER" "$line" ;;
			*) printf '%s\n' "$line" ;;
			esac
			;;
		esac
	done < "$f" > "$tmp"
	mv "$tmp" "$f"
done
if [ "$TRIMMED" -gt 0 ]; then
	say "  裁剪了 $TRIMMED 个 modules-load.d 清单"
else
	say "  modules-load.d 无需裁剪"
fi

# ---------------------------------------------------------------- 4) 固件 --
step "4) 拷贝固件"
# 4a) 触摸（novatek NT36523）：内核用 request_firmware 取这两个 blob
if [ -d "$FIRMWARE_FROM" ]; then
	mkdir -p "$OUT/usr/lib/firmware/novatek"
	cp -a "$FIRMWARE_FROM/." "$OUT/usr/lib/firmware/novatek/"
	say "  novatek: $(ls "$OUT/usr/lib/firmware/novatek" | tr '\n' ' ')"
else
	warn "no touch firmware at $FIRMWARE_FROM"
fi

# 4b) GPU：原厂那套
#     - qcom/sm8250/xiaomi/elish/a650_zap.mbn + .b00/.b01/.b02 是原厂分段，
#       mdt_loader 用固件名最后三个字符推导分段名，缺一段就加载失败；
#     - a650_gmu.bin / a650_sqe.fw 用上游 linux-firmware 的版本：
#       原厂 SQE ucode 是 0x93，内核要求 >= 0x95（a6xx_ucode_check_version），
#       上游这版是 0x112，可用。
if [ -d "$GPU_FIRMWARE_FROM" ]; then
	mkdir -p "$OUT/usr/lib/firmware"
	cp -a "$GPU_FIRMWARE_FROM/." "$OUT/usr/lib/firmware/"
	say "  GPU 固件: $(cd "$GPU_FIRMWARE_FROM" && find . -type f | sed 's|^\./||' | tr '\n' ' ')"
else
	warn "no GPU firmware at $GPU_FIRMWARE_FROM"
fi

# 4c) DSP remoteproc：上游通用版，临时方案
#     DTB 要的是厂商路径 qcom/sm8250/xiaomi/elish/{adsp,cdsp,slpi}.mbn，
#     上游通用版没有签名，remoteproc 可能拒绝加载 —— 记为 M5 的待办。
if [ -d "$DSP_FIRMWARE_FROM" ]; then
	mkdir -p "$OUT/usr/lib/firmware"
	cp -a "$DSP_FIRMWARE_FROM/." "$OUT/usr/lib/firmware/"
	cat > "$OUT/usr/lib/firmware/qcom/sm8250/xiaomi/elish/README.elish-firmware" <<'EOF'
elish 的 remoteproc 固件目前是上游通用版，不是厂商签名版。

DTB 请求的路径：
  qcom/sm8250/xiaomi/elish/adsp.mbn
  qcom/sm8250/xiaomi/elish/cdsp.mbn
  qcom/sm8250/xiaomi/elish/slpi.mbn
  qcom/sm8250/xiaomi/elish/venus.mbn   <- 还没有来源
这些文件是上游 linux-firmware 的通用版本，没有厂商签名，
remoteproc 可能拒绝加载（音频/传感器不可用）。归属 M5。
EOF
	say "  DSP 固件: $(cd "$DSP_FIRMWARE_FROM" && find . -type f | sed 's|^\./||' | tr '\n' ' ')"
else
	warn "no DSP firmware at $DSP_FIRMWARE_FROM"
fi

# ------------------------------------------------------- 5) profile 与系统配置 --
step "5) 安装 elish profile 与系统配置"
mkdir -p "$OUT/usr/libexec/armada" "$OUT/usr/lib/armada/devices"
cp -a "$REPO/system_files/usr/libexec/armada/device-env" "$OUT/usr/libexec/armada/device-env"
chmod 755 "$OUT/usr/libexec/armada/device-env"
cp -a "$REPO/system_files/usr/lib/armada/devices/xiaomi-elish.conf" \
	"$OUT/usr/lib/armada/devices/xiaomi-elish.conf"
# device-env 会 source defaults.conf，缺了它 profile 就没有默认值
if [ -f "$REPO/system_files/usr/lib/armada/devices/defaults.conf" ]; then
	cp -a "$REPO/system_files/usr/lib/armada/devices/defaults.conf" \
		"$OUT/usr/lib/armada/devices/defaults.conf"
fi
if ! grep -q 'profile=xiaomi-elish' "$OUT/usr/libexec/armada/device-env"; then
	warn "device-env has no xiaomi-elish profile line -- check the repository copy"
fi
say "  device-env + xiaomi-elish.conf 已安装"

# 主机名
echo "$HOSTNAME_NEW" > "$OUT/etc/hostname"
printf '127.0.0.1\tlocalhost\n::1\tlocalhost\n127.0.1.1\t%s\n' "$HOSTNAME_NEW" > "$OUT/etc/hosts"

# 分区标签：ext4 root 由 GPT 名字找到（与上游 tb323fu-armada 的做法一致）
cat > "$OUT/etc/fstab" <<EOF
# elish: 一块 ext4 root，靠 GPT 名字找；boot 分区（kernel + initramfs + DTB）
# 由安装器单独放在 ARMADA_BOOT 上，不在这里
PARTLABEL=$ROOT_PARTLABEL	/	ext4	defaults,noatime	0	1
EOF

# 时区
if [ -n "$TIMEZONE" ]; then
	if [ -e "$OUT/usr/share/zoneinfo/$TIMEZONE" ]; then
		ln -sf "../usr/share/zoneinfo/$TIMEZONE" "$OUT/etc/localtime"
		say "  时区: $TIMEZONE"
	else
		warn "no zoneinfo for $TIMEZONE in the source root"
	fi
fi

# 朝向：elish 的面板物理是 1600x2560 竖直（DTB 里 panel 的 rotation = 0x5a），
# 桌面跑 2560x1600 横屏，所以 Gaming Mode 取 right。
# profile 里的 ARMADA_PANEL_ORIENTATION 已经是 right，这里只做校验。
if ! grep -q "^ARMADA_PANEL_ORIENTATION=$ORIENTATION$" "$OUT/usr/lib/armada/devices/xiaomi-elish.conf"; then
	say "  注意：profile 里的 ARMADA_PANEL_ORIENTATION 与 ORIENTATION=$ORIENTATION 不一致"
fi
mkdir -p "$OUT/etc/gamescope-session-plus/sessions.d"
printf 'ORIENTATION=%s\nOUTPUT_CONNECTOR=*,DSI-1\n' "$ORIENTATION" \
	> "$OUT/etc/gamescope-session-plus/sessions.d/steam"
# 触摸校准矩阵：仓库里的 profile 把 ARMADA_DESKTOP_TOUCHSCREEN_CALIBRATION 留空
# （M4.2 还没给出结论），所以这里不写死矩阵；给了值才生成 udev 规则。
CALIB=$(sed -n 's/^ARMADA_DESKTOP_TOUCHSCREEN_CALIBRATION=//p' \
	"$OUT/usr/lib/armada/devices/xiaomi-elish.conf" | tr -d "\"'")
if [ -n "$CALIB" ]; then
	mkdir -p "$OUT/etc/udev/rules.d"
	printf 'ATTRS{name}=="NVTCapacitiveTouchScreen|NVTCapacitivePen", ENV{LIBINPUT_CALIBRATION_MATRIX}="%s"\n' \
		"$CALIB" > "$OUT/etc/udev/rules.d/99-elish-touch-gamescope.rules"
	say "  触摸校准矩阵: $CALIB"
else
	say "  触摸校准矩阵: 未定（profile 里为空，M4.2 待结论）—— 不写 udev 规则"
fi

# 这是一棵普通的 root，不是 OSTree 部署：把 bootc/ostree 的服务屏蔽掉
# （与上游 rootfs/armada/build-rootfs.sh 同一份清单）
step "5b) 屏蔽 bootc / ostree 的服务（这棵 root 不是 OSTree 部署）"
masked="ostree-remount.service ostree-finalize-staged.service ostree-finalize-staged-hold.service
	ostree-boot-complete.service ostree-prepare-root.service ostree-state-overlay@.service
	bootc-destructive-cleanup.service bootc-fetch-apply-updates.service bootc-fetch-apply-updates.timer
	bootc-finalize-staged.service bootc-generic-growpart.service bootc-publish-rhsm-facts.service
	bootc-root-setup.service bootc-status-updated.path bootc-sysusers-shadow-sync.service
	bootloader-update.service rpm-ostreed.service rpm-ostreed-automatic.service rpm-ostreed-automatic.timer
	rpm-ostree-bootstatus.service rpm-ostree-countme.service rpm-ostree-countme.timer
	rpm-ostree-fix-shadow-mode.service systemd-repart.service
	armada-bootimg-sync.service armada-esp-rename.service armada-update-reserve.service
	armada-installer-visibility.service armada-mtp.service armada-controller-type.service
	rmtfs.service tqftpserv.service ModemManager.service droid-juicer.service qbootctl.service
	bootmac-bluetooth.service"
for u in $masked; do
	rm -f "$OUT"/etc/systemd/system/*.wants/"$u"
	ln -sf /dev/null "$OUT/etc/systemd/system/$u"
done
for u in -.mount boot.mount boot-efi.mount; do
	rm -f "$OUT/etc/systemd/system/$u" "$OUT"/etc/systemd/system/*.wants/"$u"
done
if [ -e "$OUT/etc/selinux/config" ]; then
	sed -i 's/^SELINUX=.*/SELINUX=permissive/' "$OUT/etc/selinux/config"
fi

# 开发者访问（与上游 tb323fu 的做法一致）
if [ "$DEV_ACCESS" = 1 ]; then
	step "5c) 开发者访问（usb0、ttyGS0 自动登录、ssh root）"
	mkdir -p "$OUT/etc/NetworkManager/system-connections" \
		"$OUT/etc/systemd/system/serial-getty@ttyGS0.service.d" "$OUT/etc/ssh/sshd_config.d"
	cat > "$OUT/etc/NetworkManager/system-connections/elish-usb0.nmconnection" <<'EOF'
[connection]
id=elish-usb0
type=ethernet
interface-name=usb0
autoconnect=true

[ethernet]

[ipv4]
method=manual
address1=192.168.7.2/24,192.168.7.1
dns=1.1.1.1;
route-metric=1024

[ipv6]
method=disabled
EOF
	chmod 600 "$OUT/etc/NetworkManager/system-connections/elish-usb0.nmconnection"
	printf 'SUBSYSTEM=="net", KERNEL=="usb0", ENV{DEVTYPE}=="gadget", ENV{NM_UNMANAGED}="0"\n' \
		> "$OUT/etc/udev/rules.d/86-elish-usb0-managed.rules"
	printf '[Service]\nExecStart=\nExecStart=-/usr/bin/agetty --autologin root --keep-baud 115200,57600,38400,9600 - $TERM\nTimeoutStopSec=5\n' \
		> "$OUT/etc/systemd/system/serial-getty@ttyGS0.service.d/autologin.conf"
	echo "PermitRootLogin yes" > "$OUT/etc/ssh/sshd_config.d/10-elish-dev.conf"
	if [ -n "$DEV_SSH_KEYS" ] && [ -f "$DEV_SSH_KEYS" ]; then
		install -d -m 700 "$OUT/var/roothome/.ssh"
		install -m 600 "$DEV_SSH_KEYS" "$OUT/var/roothome/.ssh/authorized_keys"
	fi
fi

# ------------------------------------------------------------ 6) BLS 条目 --
step "6) 生成 BLS 条目"
mkdir -p "$OUT/boot/loader/entries"
cat > "$OUT/boot/loader/entries/elish-armada.conf" <<EOF
# elish: 正式安装用的 BLS 条目。
# 安装器（armada-installer）会把 options 改写成
#   root=UUID=<ARMADA_ROOT 的 UUID> rw boot=UUID=<ARMADA_BOOT 的 UUID> …
# 并补上 ostree=…；kshim-build-boot.py --layout installed 校验的就是这个形态。
title $BLS_TITLE
version $BLS_VERSION
options $BOOTARGS
linux /boot/Image
initrd /boot/initramfs.img
fdtdir /boot/dtb
EOF
say "  $OUT/boot/loader/entries/elish-armada.conf"

# ------------------------------------------------------------ 7) 属主修正 --
# 上游镜像的 root 里系统文件属于 root:root；本机（非 root）解出来的 OCI 层
# 已经把属主flatten 成构建者本人。这里能修就修，不能修就把命令写出来。
step "7) 属主"
if [ "$(id -u)" = 0 ]; then
	chown -R 0:0 "$OUT"
	chown -R "$ARMADA_UID:$ARMADA_GID" "$OUT/var/home/armada"
	chown 0:0 "$OUT/etc/shadow" 2>/dev/null || true
	say "  已修正为 root:root（家目录 $ARMADA_UID:$ARMADA_GID）"
else
	warn "不是 root：目录树里所有文件目前属于构建者本人（uid $(id -u)）"
	warn "刷入前请以 root 执行："
	warn "  sudo chown -R 0:0 '$OUT'"
	warn "  sudo chown -R $ARMADA_UID:$ARMADA_GID '$OUT/var/home/armada'"
fi

# ------------------------------------------------------------ 8) boot capsule --
if [ "$MAKE_CAPSULE" = 1 ]; then
	step "8) 生成 boot capsule"
	rm -rf "$CAPSULE"
	mkdir -p "$CAPSULE/boot/loader/entries" "$CAPSULE/boot/dtb/qcom"

	# kernel
	cp -a "$MODULES_FROM/vmlinuz" "$CAPSULE/boot/Image"
	say "  kernel: $CAPSULE/boot/Image"

	# DTB：默认用合并内核里的 elish DTB
	if [ -z "$DTB_LIST" ]; then
		for d in "$MODULES_FROM"/dtb/qcom/*elish*.dtb; do
			if [ -e "$d" ]; then
				DTB_LIST="$DTB_LIST $d"
			fi
		done
	fi
	[ -n "$DTB_LIST" ] || die "no DTB found (pass --dtb)"
	for d in $DTB_LIST; do
		[ -f "$d" ] || die "DTB not found: $d"
		cp -a "$d" "$CAPSULE/boot/dtb/qcom/$(basename "$d")"
		say "  dtb: qcom/$(basename "$d")"
	done

	# initrd：正式安装用的 initramfs。
	# 上游 Armada 镜像里的 /usr/lib/modules/<ver>/initramfs.img 是在 x86 构建机上
	# 生成的 early-microcode cpio（只有 kernel/x86/microcode/…），不是能启动的
	# arm64 initramfs，不能拿来用 —— 这里明确拒绝它。
	INITRD_STATE=missing
	if [ -n "$INITRD" ]; then
		[ -f "$INITRD" ] || die "initrd not found: $INITRD"
		cp -a "$INITRD" "$CAPSULE/boot/initramfs.img"
		INITRD_STATE="$INITRD"
		say "  initrd: $INITRD"
	elif [ -f "$MODULES_FROM/initramfs.img" ]; then
		cp -a "$MODULES_FROM/initramfs.img" "$CAPSULE/boot/initramfs.img"
		INITRD_STATE="$MODULES_FROM/initramfs.img"
		say "  initrd: $MODULES_FROM/initramfs.img"
	else
		warn "没有 initramfs：capsule 里不会放 initramfs.img"
		warn "正式 initramfs 必须在 ARM64 Fedora 容器里用 dracut 生成，见 INITRAMFS-HOWTO.md"
		cat > "$CAPSULE/INITRAMFS-HOWTO.md" <<'EOF'
# 正式 initramfs 的生成方法（未在本机验证）

本机（x86_64）没有可用的 ARM64 容器环境：

* `podman` 无法初始化 rootless 运行时（`/run/user/1000` 只读，
  `newuidmap: Could not set caps`）；
* `/proc/sys/fs/binfmt_misc` 没有挂载，也没有权限挂载，
  所以 `qemu-aarch64` 没有注册成 binfmt，arm64 容器起不来。

因此本目录**没有** initramfs.img —— 不要拿上游镜像里的
`/usr/lib/modules/<ver>/initramfs.img` 顶替：那个文件是在 x86 构建机上
生成的 early-microcode cpio（内容只有 `kernel/x86/microcode/…`），
不是能启动的 arm64 initramfs。

## 在有 ARM64 环境的机器上生成

仓库根 AGENTS.md 第 6 节记录了做法（dracut 必须在 ARM64 Fedora 容器里跑，
宿主的 dracut 没有 ostree 模块）。同目录的 `build-initramfs.sh` 把整套命令
固化了：

```sh
sh build-initramfs.sh --root <root 树> --modules <合并后的模块目录> --out <initramfs.img>
```

它等价于下面这些命令（在 arm64 Fedora 容器里执行）：

```sh
dnf install -y dracut ostree systemd bash cpio gzip xz libdrm
mkdir -p /var/roothome
dracut --force --no-hostonly --reproducible --xz --no-early-microcode \
       --kver 7.2.6 \
       --add ostree --add armada-splash --add armada-ostree-fallback \
       --omit "network-manager network net-lib kernel-network-modules \
               nfs cifs qemu qemu-net virtiofs lvm mdraid nvdimm \
               fips fips-crypto-policies \
               clevis clevis-pin-file clevis-pin-null clevis-pin-sss \
               clevis-pin-tang clevis-pin-tpm2 \
               fido2 pkcs11 tpm2-tss systemd-pcrphase walinuxagent" \
       --install "<需要的固件>" \
       /usr/lib/modules/7.2.6/initramfs.img 7.2.6
```

生成之后把它放到 capsule 里：

```sh
sh build-rootfs.sh --initrd /usr/lib/modules/7.2.6/initramfs.img ...
```

`build-initramfs.sh --print-command` 只打印命令不执行，可以在没有容器的
机器上核对。
EOF
	fi

	# BLS 条目（capsule 里的这份是"安装前"的模板）
	cp -a "$OUT/boot/loader/entries/elish-armada.conf" \
		"$CAPSULE/boot/loader/entries/elish-armada.conf"

	# 安装器结果模板：kshim-build-boot.py --layout installed 读的是
	# 真实安装后由 armada-installer 写出的 installer-result.json。
	cat > "$CAPSULE/installer-result.template.json" <<EOF
{
  "_comment": "模板，不是真实结果。真实文件由 armada-installer 在装机时写到 <BOOT>/installer-result.json；kshim-build-boot.py --layout installed 读它。",
  "deployment_checksum": "<ostree deployment checksum>",
  "filesystem_uuids": {
    "boot": "<ARMADA_BOOT 的 ext4 UUID>",
    "root": "<ARMADA_ROOT 的 btrfs UUID>"
  },
  "bls": "loader/entries/elish-armada.conf",
  "image": "Image",
  "initrd": "initramfs.img",
  "fdtdir": "dtb",
  "options": "root=UUID=<ARMADA_ROOT 的 UUID> rw boot=UUID=<ARMADA_BOOT 的 UUID> ... ostree=..."
}
EOF

	# 校验和清单
	( cd "$CAPSULE" && find . -type f ! -name SHA256SUMS -print0 |
		xargs -0 sha256sum > SHA256SUMS )
	say "  SHA256SUMS: $CAPSULE/SHA256SUMS"

	# capsule 状态：把"哪些是验证过的、哪些是占位"写清楚
	cat > "$CAPSULE/capsule-status.json" <<EOF
{
  "device": "xiaomi-elish",
  "kernel": "boot/Image",
  "initrd": "boot/initramfs.img",
  "initrd_state": "$INITRD_STATE",
  "dtb_dir": "boot/dtb",
  "bls": "boot/loader/entries/elish-armada.conf",
  "consumed_by": "system_files/usr/libexec/armada/kshim-build-boot.py --layout installed",
  "verified": {
    "kernel": "sha256 见 SHA256SUMS",
    "dtb": "sha256 见 SHA256SUMS",
    "initrd": "PLACEHOLDER -- 未在本机生成，详见 INITRAMFS-HOWTO.md"
  },
  "known_gaps": [
    "kshim-build-boot.py 的 INSTALLED_ELDEN_DT_REL 写死为 qcom/sm8750-lenovo-elden.dtb：用本 capsule 的目录布局实测，resolve_installed_inputs() 的 image/initrd/bls/fdtdir 四项校验都过，只在 installed:dtb-file 失败。",
    "同一文件的 REQUIRED_COMPATIBLE 写死为 lenovo,elden/qcom,sm8750：把 elish 的 DTB 放到那个名字下之后，build_dtb() 报 dtb:compatible-required:lenovo,elden（elish 的 compatible 是 xiaomi,elish + qcom,sm8250）。",
    "上面两处都在 system_files/**，本次按要求没有改，需要并行任务处理。",
    "elish 不在 kShimC 的 device_board_has_disk_boot() 列表里，磁盘引导还没打开（M6）。",
    "remoteproc 的 venus.mbn 还没有来源。"
  ]
}
EOF
	say "  capsule 状态: $CAPSULE/capsule-status.json"
fi

sync 2>/dev/null || true
step "完成"
say "root 树: $OUT ($(du -sh -x "$OUT" 2>/dev/null | cut -f1))"
if [ "$MAKE_CAPSULE" = 1 ]; then
	say "capsule: $CAPSULE"
fi
exit 0
