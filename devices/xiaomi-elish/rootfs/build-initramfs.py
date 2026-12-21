#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""构建 elish 的正式 initramfs（自制 init，不依赖 dracut 或 ARM64 容器）。

为什么不用 dracut
-----------------
合并后的 elish 7.2.6 内核里，UFS 主机驱动（ufs-qcom / ufshcd-core）和 ext4
都是**内建**的（见 lib/modules/7.2.6/modules.builtin），elish 的设备树也有
UFS 主机节点 ufshc@1d84000。也就是说从内部 UFS 引导时，initramfs 不需要
加载任何存储模块就能认出 rootfs 分区——dracut 在这里能提供的主要价值已经
没有了，剩下的只是一次挂载 + 一次 switch_root。

本脚本产出的 initramfs 里只有一个静态 aarch64 init（init-rootfs.c）：
按内核命令行的 root=（PARTLABEL=/UUID=/LABEL=/设备路径）定位并挂载 rootfs，
然后 bind mount /dev /proc /sys → chdir → chroot → exec /sbin/init。

dracut 路线没有删除：devices/xiaomi-elish/rootfs/build-initramfs.sh 保留了
它在 ARM64 容器里跑 dracut 的完整命令。它的价值在将来改用 btrfs + OSTree
部署时体现（ostree 支持、自带的 systemd/udev 工具链），届时应切换过去。
在 ext4 + 普通 root 的当前形态下，自制 init 更小、更可控，也不需要容器。

输出策略
--------
initramfs 体积上限 12 MiB（ARMADA_BOOT 的 initrd 上限远大于此，但 boot 分区
预算紧张，见 devices/xiaomi-elish/docs/M4-PLAN.md）。正式路径下 UFS/ext4 已
内建，所以默认**不打包任何内核模块**；只有 --usb 时才额外带上 dwc3/USB PHY
模块（USB 引导形态要靠它们枚举 U 盘）。

本脚本只读仓库与 root 树，不接触任何设备。
"""

import argparse
import gzip
import hashlib
import os
import shutil
import stat
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
DEFAULT_SOURCE = os.path.join(HERE, "init-rootfs.c")
DEFAULT_CC = "aarch64-linux-gnu-gcc"
DEFAULT_LIMIT = 12 * 1024 * 1024

CPIO_MAGIC = b"070701"

# USB 引导形态需要的模块（相对 <modules>/ 的路径）。
# 顺序有讲究：PHY 先于 dwc3。
USB_MODULES = (
    "kernel/drivers/phy/qualcomm/phy-qcom-snps-femto-v2.ko",
    "kernel/drivers/phy/qualcomm/phy-qcom-qusb2.ko",
    "kernel/drivers/usb/dwc3/dwc3-qcom-legacy.ko",
    "kernel/drivers/usb/dwc3/dwc3-qcom.ko",
)


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def pad4(data):
    return data + b"\x00" * ((4 - len(data) % 4) % 4)


def cpio_entry(name, mode, data=b"", rdev=(0, 0), nlink=None, ino=0):
    name_bytes = name.encode("utf-8") + b"\x00"
    if nlink is None:
        nlink = 2 if stat.S_ISDIR(mode) else 1
    fields = [
        ino, mode, 0, 0, nlink, 0, len(data),
        0, 0, rdev[0], rdev[1], len(name_bytes), 0,
    ]
    header = CPIO_MAGIC + b"".join(b"%08X" % value for value in fields)
    # newc aligns header+name (110 + namesize) and then the file data to 4
    # bytes.  Padding namesize itself to 4 is wrong because 110 % 4 == 2.
    name_pad = b"\x00" * ((4 - (len(header) + len(name_bytes)) % 4) % 4)
    return header + name_bytes + name_pad + pad4(data)


def build_cpio(root, entries):
    chunks = []
    for index, entry in enumerate(sorted(entries, key=lambda item: item[0])):
        name = entry[0]
        mode = entry[1]
        path = os.path.join(root, name) if name != "." else root
        if stat.S_ISREG(mode):
            with open(path, "rb") as handle:
                data = handle.read()
        elif stat.S_ISLNK(mode):
            data = os.readlink(path).encode("utf-8")
        else:
            data = b""
        chunks.append(cpio_entry(name, mode, data, entry[2], ino=index + 1))
    chunks.append(cpio_entry("TRAILER!!!", 0, ino=len(chunks) + 1))
    return b"".join(chunks)


def compile_init(cc, source, init_out):
    env = dict(os.environ)
    env["SOURCE_DATE_EPOCH"] = "0"
    cmd = [
        cc, "-static", "-Os", "-s", "-fno-ident", "-Wl,--build-id=none",
        "-Wall", "-Wextra", "-o", init_out, source,
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if proc.returncode != 0:
        raise SystemExit("error: compile failed:\n%s\n%s"
                         % (proc.stdout, proc.stderr))
    if proc.stderr.strip():
        sys.stderr.write(proc.stderr)


def make_root(root, init_path, modules_dir, with_usb):
    """在 root 里摆好 init、目录与（可选的）USB 模块。"""
    os.makedirs(root)
    for directory in ("dev", "proc", "sys", "tmp", "run", "etc", "newroot"):
        os.makedirs(os.path.join(root, directory), mode=0o755)
    shutil.copyfile(init_path, os.path.join(root, "init"))
    os.chmod(os.path.join(root, "init"), 0o755)

    entries = [
        (".", stat.S_IFDIR | 0o755, (0, 0)),
        ("dev", stat.S_IFDIR | 0o755, (0, 0)),
        ("proc", stat.S_IFDIR | 0o755, (0, 0)),
        ("sys", stat.S_IFDIR | 0o755, (0, 0)),
        ("tmp", stat.S_IFDIR | 0o755, (0, 0)),
        ("run", stat.S_IFDIR | 0o755, (0, 0)),
        ("etc", stat.S_IFDIR | 0o755, (0, 0)),
        ("newroot", stat.S_IFDIR | 0o755, (0, 0)),
        ("init", stat.S_IFREG | 0o755, (0, 0)),
        # Fallbacks in case devtmpfs is unavailable; init mounts devtmpfs over
        # /dev when it can, so these nodes are harmless.
        ("dev/console", stat.S_IFCHR | 0o600, (5, 1)),
        ("dev/null", stat.S_IFCHR | 0o666, (1, 3)),
        ("dev/kmsg", stat.S_IFCHR | 0o600, (1, 11)),
        ("dev/tty0", stat.S_IFCHR | 0o600, (4, 0)),
    ]

    if not with_usb:
        return entries

    # USB 引导形态：带上 dwc3 / USB PHY 模块。
    kver = os.path.basename(os.path.normpath(modules_dir))
    for relative in USB_MODULES:
        source = os.path.join(modules_dir, relative)
        if not os.path.isfile(source):
            raise SystemExit("error: missing USB module: %s" % source)
        target = os.path.join(root, "lib/modules/%s/%s" % (kver, relative))
        os.makedirs(os.path.dirname(target), mode=0o755, exist_ok=True)
        shutil.copyfile(source, target)
        os.chmod(target, 0o644)
        entries.append(("lib/modules/%s/%s" % (kver, relative),
                        stat.S_IFREG | 0o644, (0, 0)))
    for directory in ("lib", "lib/modules", "lib/modules/%s" % kver):
        path = os.path.join(root, directory)
        if not os.path.isdir(path):
            os.makedirs(path, mode=0o755)
        entries.append((directory, stat.S_IFDIR | 0o755, (0, 0)))
    return entries


def main():
    parser = argparse.ArgumentParser(
        description="构建 elish 的正式 initramfs（自制 init）")
    parser.add_argument("--source", default=DEFAULT_SOURCE,
                        help="init 的 C 源文件（默认 init-rootfs.c）")
    parser.add_argument("--modules",
                        default=os.path.join(REPO, "_build/elish-m4/kernel-merged/lib/modules/7.2.6"),
                        help="内核模块目录（--usb 时用它取 USB 模块）")
    parser.add_argument("--out", required=True, help="输出的 initramfs")
    parser.add_argument("--cc", default=DEFAULT_CC, help="交叉编译器")
    parser.add_argument("--usb", action="store_true",
                        help="打包 USB PHY/dwc3 模块（USB 引导形态）")
    parser.add_argument("--limit", type=int, default=DEFAULT_LIMIT,
                        help="体积上限（字节，默认 12 MiB）")
    parser.add_argument("--report", help="把构建摘要写到这个 JSON 文件")
    args = parser.parse_args()

    source = os.path.abspath(args.source)
    out = os.path.abspath(args.out)
    modules_dir = os.path.abspath(args.modules)

    if not os.path.isfile(source):
        raise SystemExit("error: init source not found: %s" % source)

    os.makedirs(os.path.dirname(out), exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="elish-initramfs.") as tmp:
        init_path = os.path.join(tmp, "init")
        compile_init(args.cc, source, init_path)
        root = os.path.join(tmp, "root")
        entries = make_root(root, init_path, modules_dir, args.usb)
        blob = build_cpio(root, entries)

    # 固定 mtime 的 gzip，让同样的输入产出同样的字节。
    payload = gzip.compress(blob, compresslevel=9, mtime=0)

    if len(payload) > args.limit:
        raise SystemExit("error: initramfs is %d bytes, over the %d byte limit"
                         % (len(payload), args.limit))

    with open(out, "wb") as handle:
        handle.write(payload)

    summary = {
        "source": source,
        "out": out,
        "bytes": len(payload),
        "uncompressed_bytes": len(blob),
        "sha256": sha256_bytes(payload),
        "usb_modules": bool(args.usb),
        "entries": len(entries),
    }
    print("initramfs: %s" % out)
    print("bytes    : %d (limit %d)" % (len(payload), args.limit))
    print("sha256   : %s" % summary["sha256"])
    if args.report:
        import json
        with open(args.report, "w", encoding="utf-8") as handle:
            json.dump(summary, handle, indent=2, sort_keys=True)
            handle.write("\n")
        print("report   : %s" % args.report)


if __name__ == "__main__":
    main()
