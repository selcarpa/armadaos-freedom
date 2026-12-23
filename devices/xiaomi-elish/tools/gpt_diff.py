#!/usr/bin/env python3
"""比较两份 GPT JSON（出厂基线 vs 设备实测），报告差异。

用法:
    python3 gpt_diff.py <baseline.json> <device.json>

两份 JSON 由 devices/xiaomi-elish/tools/parse_gpt.py --json 生成。
退出码: 0 = 完全一致, 1 = 存在差异。
"""

import json
import sys


def index_by_name(partitions):
    return {p["name"]: p for p in partitions}


def main():
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2

    with open(sys.argv[1]) as f:
        base = json.load(f)
    with open(sys.argv[2]) as f:
        dev = json.load(f)

    pa = index_by_name(base["partitions"])
    pb = index_by_name(dev["partitions"])

    only_base = sorted(set(pa) - set(pb))
    only_dev = sorted(set(pb) - set(pa))
    if only_base:
        print(f"  仅出厂有: {', '.join(only_base)}")
    if only_dev:
        print(f"  仅设备有: {', '.join(only_dev)}")

    changed = 0
    for name in sorted(set(pa) & set(pb)):
        x, y = pa[name], pb[name]
        if (x["first_lba"], x["last_lba"]) != (y["first_lba"], y["last_lba"]):
            changed += 1
            print(
                f"  {name:24} 出厂 {x['first_lba']}..{x['last_lba']}"
                f"   设备 {y['first_lba']}..{y['last_lba']}"
            )

    ha, hb = base["header"], dev["header"]
    for key in ("first_usable_lba", "last_usable_lba", "partition_entry_lba"):
        if ha[key] != hb[key]:
            changed += 1
            print(f"  {key}: 出厂 {ha[key]}   设备 {hb[key]}")

    # 设备侧 GPT 容量与出厂基线的差异，往往意味着 LUN 被重建过
    cap_base = (ha["last_usable_lba"] + 1) * base["sector_size"]
    cap_dev = (hb["last_usable_lba"] + 1) * dev["sector_size"]
    if cap_base != cap_dev:
        changed += 1
        print(f"  容量: 出厂 {cap_base} 字节   设备 {cap_dev} 字节")

    if changed or only_base or only_dev:
        print(f"  → 共 {changed + len(only_base) + len(only_dev)} 处差异")
        return 1
    print("  分区表与出厂完全一致")
    return 0


if __name__ == "__main__":
    sys.exit(main())
