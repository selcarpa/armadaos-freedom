#!/usr/bin/env python3
"""解析 UFS GPT（出厂 gpt_both<LUN>.bin 或设备读取到的原始扇区）。

用法:
    python3 parse_gpt.py gpt_both0.bin            # 解析并打印分区表
    python3 parse_gpt.py gpt_both0.bin --json     # 输出 JSON
    python3 parse_gpt.py gpt_both0.bin --compare gpt_both4.bin

来源: 原厂固件包 images/gpt_both<LUN>.bin（45056 字节，含主表+备份表）。
GPT 头固定在偏移 4096；分区项数组在 GPT 头的 partition_entry_lba 处。
扇区大小按 elish 的 4096 字节（SECTOR_SIZE_IN_BYTES）。
"""

import argparse
import json
import struct
import sys

GPT_SIGNATURE = b"EFI PART"
# 出厂 gpt_both<LUN>.bin：LBA 0 = 保护 MBR，LBA 1 = GPT 头
HEADER_OFFSET = 4096
DEFAULT_SECTOR_SIZE = 4096


def parse_header(blob, offset=HEADER_OFFSET):
    """解析 GPT 头，返回头字段字典。"""
    if blob[offset:offset + len(GPT_SIGNATURE)] != GPT_SIGNATURE:
        raise ValueError(f"偏移 {offset} 处不是 GPT 头")
    (
        _sig,
        _revision,
        header_size,
        _header_crc,
        _reserved,
        current_lba,
        backup_lba,
        first_usable_lba,
        last_usable_lba,
    ) = struct.unpack_from("<8sIIIIQQQQ", blob, offset)
    entry_lba, num_entries, entry_size, entries_crc = struct.unpack_from(
        "<QIII", blob, offset + 72
    )
    disk_guid = blob[offset + 56:offset + 72]
    return {
        "current_lba": current_lba,
        "backup_lba": backup_lba,
        "first_usable_lba": first_usable_lba,
        "last_usable_lba": last_usable_lba,
        "partition_entry_lba": entry_lba,
        "num_entries": num_entries,
        "entry_size": entry_size,
        "entries_crc": entries_crc,
        "disk_guid": disk_guid.hex(),
        "header_size": header_size,
    }


def parse_entries(blob, header, sector_size=DEFAULT_SECTOR_SIZE):
    """解析分区项数组，返回分区列表（按起始 LBA 排序）。"""
    start = header["partition_entry_lba"] * sector_size
    end = start + header["num_entries"] * header["entry_size"]
    if end > len(blob):
        raise ValueError(
            f"分区项数组超出文件范围 (需要 {end} 字节，文件 {len(blob)} 字节)。"
            "该文件只含 GPT 头，未含分区项——请改用 gpt_both<LUN>.bin"
        )

    partitions = []
    for i in range(header["num_entries"]):
        base = start + i * header["entry_size"]
        entry = blob[base:base + header["entry_size"]]
        if len(entry) < 128:
            break
        type_guid = entry[0:16]
        part_guid = entry[16:32]
        first_lba, last_lba, attributes = struct.unpack_from("<QQQ", entry, 32)
        name = entry[56:128].decode("utf-16-le").rstrip("\x00")
        if not name:
            continue
        partitions.append(
            {
                "index": i,
                "name": name,
                "first_lba": first_lba,
                "last_lba": last_lba,
                "size_sectors": last_lba - first_lba + 1,
                "size_bytes": (last_lba - first_lba + 1) * sector_size,
                "size_mib": (last_lba - first_lba + 1) * sector_size / 1024 / 1024,
                "type_guid": type_guid.hex(),
                "partition_guid": part_guid.hex(),
                "attributes": attributes,
                "empty": last_lba < first_lba,
            }
        )
    partitions.sort(key=lambda p: p["first_lba"])
    return partitions


def free_ranges(partitions, header):
    """计算 GPT 可用区内的空闲扇区段。"""
    free = []
    cursor = header["first_usable_lba"]
    for p in partitions:
        if p["empty"]:
            continue
        if p["first_lba"] > cursor:
            free.append((cursor, p["first_lba"] - 1))
        cursor = max(cursor, p["last_lba"] + 1)
    if cursor <= header["last_usable_lba"]:
        free.append((cursor, header["last_usable_lba"]))
    return free


def load(path, sector_size=DEFAULT_SECTOR_SIZE):
    blob = open(path, "rb").read()
    header = parse_header(blob)
    partitions = parse_entries(blob, header, sector_size)
    return header, partitions, free_ranges(partitions, header)


def print_table(path, header, partitions, free, sector_size=DEFAULT_SECTOR_SIZE):
    cap = (header["last_usable_lba"] + 1) * sector_size
    print(f"文件: {path}")
    print(
        f"GPT 容量: {cap} 字节 = {cap / 1024 ** 3:.3f} GiB "
        f"({header['last_usable_lba'] + 1} LBA @ {sector_size} B)"
    )
    print(
        f"可用区: LBA {header['first_usable_lba']}..{header['last_usable_lba']}  "
        f"主表 LBA {header['current_lba']}  备份表 LBA {header['backup_lba']}"
    )
    print(f"分区数: {len(partitions)}")
    print()
    print(f"{'#':>3} {'名称':24} {'起始LBA':>10} {'结束LBA':>10} {'大小MiB':>10}  备注")
    for p in partitions:
        note = "空分区(grow)" if p["empty"] else ""
        print(
            f"{p['index']:>3} {p['name']:24} {p['first_lba']:>10} "
            f"{p['last_lba']:>10} {p['size_mib']:>10.2f}  {note}"
        )
    if free:
        print("\n空闲段:")
        for a, b in free:
            print(f"  LBA {a}..{b} = {(b - a + 1) * sector_size / 1024 / 1024:.2f} MiB")
    else:
        print("\n空闲段: 无（已用满）")


def main():
    ap = argparse.ArgumentParser(description="解析 UFS GPT")
    ap.add_argument("gpt_file", help="gpt_both<LUN>.bin 或设备读取的原始 GPT 扇区")
    ap.add_argument("--json", action="store_true", help="输出 JSON")
    ap.add_argument("--sector-size", type=int, default=DEFAULT_SECTOR_SIZE)
    ap.add_argument("--compare", metavar="OTHER", help="与另一个 GPT 文件比较")
    args = ap.parse_args()

    header, partitions, free = load(args.gpt_file, args.sector_size)

    if args.json:
        out = {
            "source": args.gpt_file,
            "sector_size": args.sector_size,
            "header": header,
            "partitions": partitions,
            "free_ranges": [
                {"first_lba": a, "last_lba": b, "size_bytes": (b - a + 1) * args.sector_size}
                for a, b in free
            ],
        }
        print(json.dumps(out, indent=2, ensure_ascii=False))
        return 0

    print_table(args.gpt_file, header, partitions, free, args.sector_size)

    if args.compare:
        h2, p2, f2 = load(args.compare, args.sector_size)
        print(f"\n=== 比较: {args.compare}")
        n1 = {p["name"]: p for p in partitions}
        n2 = {p["name"]: p for p in p2}
        only1 = sorted(set(n1) - set(n2))
        only2 = sorted(set(n2) - set(n1))
        if only1:
            print(f"仅在 {args.gpt_file}: {', '.join(only1)}")
        if only2:
            print(f"仅在 {args.compare}: {', '.join(only2)}")
        diff = False
        for name in sorted(set(n1) & set(n2)):
            a, b = n1[name], n2[name]
            if (a["first_lba"], a["last_lba"]) != (b["first_lba"], b["last_lba"]):
                diff = True
                print(
                    f"  {name:24} {a['first_lba']}..{a['last_lba']}  !=  "
                    f"{b['first_lba']}..{b['last_lba']}"
                )
        if not diff and not only1 and not only2:
            print("  分区表完全一致")
    return 0


if __name__ == "__main__":
    sys.exit(main())
