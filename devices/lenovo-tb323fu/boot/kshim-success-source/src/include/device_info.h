/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Read-only device information derived from an already validated runtime FDT.
 *
 * device_info_read() fills a fixed-size, caller-owned record. It never
 * allocates, never writes to the device tree and never touches hardware or
 * MMIO; the blob is strictly read-only input and must already have been
 * accepted by dt_validate() before the call. The record is fully
 * zero-initialized first, then populated, so an unknown or missing value is
 * always observable as an explicit unknown state:
 *   - board / soc: DEVICE_BOARD_UNKNOWN / DEVICE_SOC_UNKNOWN
 *   - model / compatible: empty string, *_known == false
 *   - dt_reported_ram_bytes == 0 with ram_known == false
 *
 * Board identity uses exact root-compatible evidence and, for the measured
 * stock profile below, the active primary-panel reference; the model text, a
 * generic SoC identifier alone, a prefix or a case-folded match never
 * identifies a board:
 *   - DEVICE_BOARD_TB322FC: exact "lenovo,elden" together with exact
 *     "qcom,sm8750" (the trusted Linux TB322FC reference), or the alternate
 *     strict stock fingerprint described below.
 *   - DEVICE_BOARD_TB323FU: exact "lenovo,tb323fu" or exact "lenovo,baldur".
 *   - DEVICE_BOARD_TB710FU: exact "lenovo,tb710fu" (the Linux reference), or
 *     the strict stock fingerprint described below.
 *   - DEVICE_BOARD_ELISH: the single documented model-text exception. The
 *     Xiaomi ABL runtime DT carries no "xiaomi,elish" root entry; it advertises
 *     the Kona MTP reference board ("qcom,kona-mtp") and puts the codename in
 *     the model text ("Qualcomm Technologies, Inc. xiaomi elish"). Both
 *     signals are required: a Kona-family root compatible AND a model that
 *     contains "elish". A Kona board without that codename stays UNKNOWN.
 *   - "qcom,canoep" alone is a SoC marker, not a board identity.
 * Conflicting board evidence leave the board UNKNOWN; unrelated
 * devices that share a SoC keep the board UNKNOWN.
 *
 * The alternate strict TB322FC stock fingerprint is the measured .096
 * active-reference shape only. It requires an exact root "qcom,sunp" with no
 * SM8850-family marker, plus an enabled exact "/soc/qcom,dsi-display-primary"
 * (single "qcom,dsi-display" compatible, "primary" label) whose single-u32
 * "qcom,dsi-default-panel" uniquely resolves to the enabled exact Elden
 * NT36523 3K panel node with the exact "qcom,mdss-dsi-panel-name". The .259 BL
 * runtime FDT stays unverified, any unmatched generic-SoC tree stays UNKNOWN,
 * and a mere standby panel never counts.
 *
 * The strict TB710FU stock fingerprint uses the same active-reference shape:
 * an exact root "qcom,pineapple" or "qcom,pineapplep" with no SM8750- or
 * SM8850-family marker, whose primary display resolves to the enabled
 * "qcom,mdss_dsi_nt36532_wqhd_dual_dsi_dsc_vid" node with the exact panel name
 * "nt36532_wqhd_dual_dsi_dsc_vid". Lenovo's stock SM8650 overlays carry no
 * Lenovo compatible, so the generic Pineapple root alone never names a board.
 *
 * The SoC is classified independently from exact entries:
 *   - DEVICE_SOC_SM8750: "qcom,sun", "qcom,sunp" or "qcom,sm8750".
 *   - DEVICE_SOC_SM8850: "qcom,canoe", "qcom,canoep", "qcom,kaanapali" or
 *     "qcom,sm8850".
 *   - DEVICE_SOC_SM8650: "qcom,pineapple", "qcom,pineapplep" or "qcom,sm8650".
 *   - DEVICE_SOC_SM8250: "qcom,sm8250" or any compatible entry beginning with
 *     the "qcom,kona" family prefix (Kona is SM8250; the ABL runtime DT uses
 *     "qcom,kona-mtp").
 * Entries from more than one group leave the SoC UNKNOWN.
 *
 * The compatible field preserves the original root compatible list verbatim
 * as a NUL-separated list: whole entries are copied while they fit and
 * compatible_length counts every copied byte including the NUL separators. If
 * one entry does not fit, the copy stops and compatible_truncated is set;
 * classification always uses the complete original list, never this copy. A
 * malformed list (empty entries or a missing terminal NUL) yields an empty
 * compatible, compatible_known == false and no classifications at all. The
 * model copy may likewise truncate; it stays NUL-terminated and sets
 * model_truncated.
 *
 * dt_reported_ram_bytes is an unadjusted sum of the sizes of the reg entries
 * of all enabled root-level memory nodes, decoded with the root
 * #address-cells / #size-cells (default 2/1, only 1 or 2 supported). It is DT
 * reported RAM only: overlapping or duplicate ranges are not normalized,
 * reservations are not subtracted, and it is neither available nor physical
 * RAM. Any enabled memory node with a missing or malformed reg, an unsupported
 * cell count, a zero-sized tuple, an address-end overflow, or a sum overflow
 * makes the whole total unknown (ram_known == false, zero bytes). Disabled
 * memory nodes are excluded; with no enabled memory node the total is unknown.
 */
enum device_board {
    DEVICE_BOARD_UNKNOWN = 0,
    DEVICE_BOARD_TB322FC,
    DEVICE_BOARD_TB323FU,
    DEVICE_BOARD_TB710FU,
    DEVICE_BOARD_ELISH,
};

/* The ARMADA_BOOT boot manifest carries the board id as a plain number, and
 * the manifest producer registers the same id for every disk-boot model in
 * system_files/usr/lib/armada/updates/models.py.  The enum values are that
 * id, so they must never be reordered or renumbered: TB322FC 1, TB323FU 2,
 * TB710FU 3, elish 4. */
_Static_assert(DEVICE_BOARD_TB322FC == 1, "TB322FC board id must stay 1");
_Static_assert(DEVICE_BOARD_TB323FU == 2, "TB323FU board id must stay 2");
_Static_assert(DEVICE_BOARD_TB710FU == 3, "TB710FU board id must stay 3");
_Static_assert(DEVICE_BOARD_ELISH == 4, "elish board id must stay 4");

/*
 * Boards with the ARMADA_BOOT disk boot: the launcher loads the signed Linux
 * kernel, initramfs and board DTB from ARMADA_BOOT (board id = the enum value,
 * the same id the signed boot manifest carries).  Keep in sync with disk_boot
 * in system_files/usr/lib/armada/updates/models.py.
 *
 * elish (Mi Pad 5 Pro, SM8250/Kona) takes the same ARMADA_BOOT path as
 * board id 4.  Its runtime DT identity is already proven (Kona-family
 * compatible plus the "xiaomi elish" model text), so the disk boot only
 * needs the board id and the on-disk directory name; the native UFS/SMMU
 * profile is a separate, still unmeasured gate (see storage_settings_native.c).
 */
static inline bool device_board_has_disk_boot(enum device_board board)
{
    return board == DEVICE_BOARD_TB322FC || board == DEVICE_BOARD_TB323FU ||
           board == DEVICE_BOARD_TB710FU || board == DEVICE_BOARD_ELISH;
}

enum device_soc {
    DEVICE_SOC_UNKNOWN = 0,
    DEVICE_SOC_SM8750,
    DEVICE_SOC_SM8850,
    DEVICE_SOC_SM8650,
    DEVICE_SOC_SM8250,
};

struct device_info {
    enum device_board board;
    enum device_soc soc;
    char model[128];
    bool model_known;
    bool model_truncated;
    char compatible[256];
    size_t compatible_length;
    bool compatible_known;
    bool compatible_truncated;
    uint64_t dt_reported_ram_bytes;
    bool ram_known;
};

/* Populate info from validated_fdt. validated_fdt must have passed
 * dt_validate(); info is caller-owned and fully overwritten. */
void device_info_read(const void *validated_fdt, struct device_info *info);
