/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * boot_disk_load_test.c
 *
 * Host tests for the ARMADA_BOOT board path table
 * (src/core/boot_disk_load.c).
 *
 * The loader is the production file; only the ext4 reader is stubbed, so the
 * test observes which fixed absolute path the loader asks for and lets the
 * real manifest verifier and the real SHA-256 checks run on the fixture from
 * tests/include/armada_disk_boot_fixture.h.
 *
 * The elish board (id 4) must read its manifest, signature and board DTB
 * from /armada/boot/ELISH/ and its recovery counterparts from
 * /armada/recovery/ELISH/, while the kernel and the initramfs stay shared.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "boot_disk_load.h"
#include "boot_ext4.h"
#include "device_info.h"

#include "armada_disk_boot_fixture.h"

#define MAX_READS 8

static struct kshim_blockdev g_dev;
static struct kshim_partition g_part;

static char g_paths[MAX_READS][96];
static int g_read_count;
static int g_fail_dtb;

static uint8_t g_kernel[ARMADA_FIXTURE_KERNEL_BYTES];
static uint8_t g_initrd[ARMADA_FIXTURE_INITRD_BYTES];
static uint8_t g_dtb[ARMADA_FIXTURE_DTB_BYTES];

/* The stub reader serves the fixture payload and records every requested
 * path.  An unknown path fails, exactly like a missing file. */
int kshim_ext4_read_file(const struct kshim_blockdev *dev,
                         const struct kshim_partition *part,
                         const char *path,
                         void *out,
                         size_t capacity,
                         size_t *bytes_out,
                         void *scratch,
                         size_t scratch_bytes)
{
    (void)dev;
    (void)part;
    (void)scratch;
    (void)scratch_bytes;

    if (bytes_out)
        *bytes_out = 0;
    if (!path || g_read_count >= MAX_READS)
        return -1;
    snprintf(g_paths[g_read_count], sizeof(g_paths[0]), "%s", path);
    ++g_read_count;

    if (strcmp(path, "/armada/boot/ELISH/manifest.bin") == 0 ||
        strcmp(path, "/armada/recovery/ELISH/manifest.bin") == 0) {
        if (capacity < sizeof(armada_fixture_manifest))
            return -1;
        memcpy(out, armada_fixture_manifest, sizeof(armada_fixture_manifest));
        if (bytes_out)
            *bytes_out = sizeof(armada_fixture_manifest);
        return 0;
    }
    if (strcmp(path, "/armada/boot/ELISH/manifest.sig") == 0 ||
        strcmp(path, "/armada/recovery/ELISH/manifest.sig") == 0) {
        if (capacity < sizeof(armada_fixture_signature))
            return -1;
        memcpy(out, armada_fixture_signature,
               sizeof(armada_fixture_signature));
        if (bytes_out)
            *bytes_out = sizeof(armada_fixture_signature);
        return 0;
    }
    if (strcmp(path, "/armada/boot/ELISH/board.dtb") == 0 ||
        strcmp(path, "/armada/recovery/ELISH/board.dtb") == 0) {
        if (capacity < ARMADA_FIXTURE_DTB_BYTES)
            return -1;
        armada_fixture_fill(out, ARMADA_FIXTURE_DTB_BYTES,
                            ARMADA_FIXTURE_DTB_SEED);
        if (g_fail_dtb)
            ((uint8_t *)out)[0] ^= 0xffu;
        if (bytes_out)
            *bytes_out = ARMADA_FIXTURE_DTB_BYTES;
        return 0;
    }
    if (strcmp(path, "/armada/boot/kernel.img") == 0 ||
        strcmp(path, "/armada/recovery/kernel.img") == 0) {
        if (capacity < ARMADA_FIXTURE_KERNEL_BYTES)
            return -1;
        armada_fixture_fill(out, ARMADA_FIXTURE_KERNEL_BYTES,
                            ARMADA_FIXTURE_KERNEL_SEED);
        if (bytes_out)
            *bytes_out = ARMADA_FIXTURE_KERNEL_BYTES;
        return 0;
    }
    if (strcmp(path, "/armada/boot/initramfs.img") == 0 ||
        strcmp(path, "/armada/recovery/initramfs.img") == 0) {
        if (capacity < ARMADA_FIXTURE_INITRD_BYTES)
            return -1;
        armada_fixture_fill(out, ARMADA_FIXTURE_INITRD_BYTES,
                            ARMADA_FIXTURE_INITRD_SEED);
        if (bytes_out)
            *bytes_out = ARMADA_FIXTURE_INITRD_BYTES;
        return 0;
    }
    return -1;
}

static int g_place_calls;

static int test_place(void *ctx, const void *verified_dtb, size_t dtb_bytes,
                       struct kshim_disk_boot_buffers *buffers)
{
    uint8_t expected[ARMADA_FIXTURE_DTB_BYTES];

    (void)ctx;
    ++g_place_calls;
    assert(dtb_bytes == ARMADA_FIXTURE_DTB_BYTES);
    armada_fixture_fill(expected, ARMADA_FIXTURE_DTB_BYTES,
                        ARMADA_FIXTURE_DTB_SEED);
    assert(memcmp(verified_dtb, expected, sizeof(expected)) == 0);

    buffers->kernel = g_kernel;
    buffers->kernel_capacity = sizeof(g_kernel);
    buffers->initrd = g_initrd;
    buffers->initrd_capacity = sizeof(g_initrd);
    buffers->dtb = g_dtb;
    buffers->dtb_capacity = sizeof(g_dtb);
    return 0;
}

static void reset(void)
{
    memset(g_paths, 0, sizeof(g_paths));
    g_read_count = 0;
    g_fail_dtb = 0;
    g_place_calls = 0;
    memset(g_kernel, 0, sizeof(g_kernel));
    memset(g_initrd, 0, sizeof(g_initrd));
    memset(g_dtb, 0, sizeof(g_dtb));
}

static int load(uint32_t board, bool recovery,
                struct kshim_disk_manifest *manifest)
{
    struct kshim_disk_boot_buffers buffers;
    uint8_t dtb_scratch[ARMADA_FIXTURE_DTB_BYTES * 2];
    uint8_t scratch[KSHIM_EXT4_SCRATCH_BYTES];

    memset(&buffers, 0, sizeof(buffers));
    memset(manifest, 0, sizeof(*manifest));
    return kshim_disk_boot_read(&g_dev, &g_part, armada_fixture_public_key,
                                board, recovery, dtb_scratch,
                                sizeof(dtb_scratch), test_place, NULL,
                                &buffers, manifest, scratch, sizeof(scratch));
}

/* The elish board (id 4) reads its own directory and loads the payload. */
static void test_elish_normal_paths(void)
{
    struct kshim_disk_manifest manifest;
    int rc;

    reset();
    rc = load(4u, false, &manifest);
    assert(rc == 0);
    assert(g_read_count == 5);
    assert(strcmp(g_paths[0], "/armada/boot/ELISH/manifest.bin") == 0);
    assert(strcmp(g_paths[1], "/armada/boot/ELISH/manifest.sig") == 0);
    assert(strcmp(g_paths[2], "/armada/boot/ELISH/board.dtb") == 0);
    assert(strcmp(g_paths[3], "/armada/boot/kernel.img") == 0);
    assert(strcmp(g_paths[4], "/armada/boot/initramfs.img") == 0);
    assert(g_place_calls == 1);

    assert(manifest.kernel_bytes == ARMADA_FIXTURE_KERNEL_BYTES);
    assert(manifest.initrd_bytes == ARMADA_FIXTURE_INITRD_BYTES);
    assert(manifest.dtb_bytes == ARMADA_FIXTURE_DTB_BYTES);

    /* The placed buffers hold the authenticated payload. */
    {
        uint8_t expected[ARMADA_FIXTURE_KERNEL_BYTES];

        armada_fixture_fill(expected, sizeof(expected),
                            ARMADA_FIXTURE_KERNEL_SEED);
        assert(memcmp(g_kernel, expected, sizeof(expected)) == 0);
        armada_fixture_fill(expected, ARMADA_FIXTURE_INITRD_BYTES,
                            ARMADA_FIXTURE_INITRD_SEED);
        assert(memcmp(g_initrd, expected, ARMADA_FIXTURE_INITRD_BYTES) == 0);
        armada_fixture_fill(expected, ARMADA_FIXTURE_DTB_BYTES,
                            ARMADA_FIXTURE_DTB_SEED);
        assert(memcmp(g_dtb, expected, ARMADA_FIXTURE_DTB_BYTES) == 0);
    }
}

/* The recovery generation of the elish board has its own directory. */
static void test_elish_recovery_paths(void)
{
    struct kshim_disk_manifest manifest;
    int rc;

    reset();
    rc = load(4u, true, &manifest);
    assert(rc == 0);
    assert(g_read_count == 5);
    assert(strcmp(g_paths[0], "/armada/recovery/ELISH/manifest.bin") == 0);
    assert(strcmp(g_paths[1], "/armada/recovery/ELISH/manifest.sig") == 0);
    assert(strcmp(g_paths[2], "/armada/recovery/ELISH/board.dtb") == 0);
    assert(strcmp(g_paths[3], "/armada/recovery/kernel.img") == 0);
    assert(strcmp(g_paths[4], "/armada/recovery/initramfs.img") == 0);
    assert(g_place_calls == 1);
}

/* A board id without a path table entry never touches the partition. */
static void test_unknown_board_reads_nothing(void)
{
    struct kshim_disk_manifest manifest;
    int rc;

    reset();
    rc = load(5u, false, &manifest);
    assert(rc != 0);
    assert(g_read_count == 0);
    assert(g_place_calls == 0);

    reset();
    rc = load(0u, false, &manifest);
    assert(rc != 0);
    assert(g_read_count == 0);
    assert(g_place_calls == 0);
}

/* The existing board directories are unchanged. */
static void test_other_board_paths(void)
{
    struct kshim_disk_manifest manifest;

    reset();
    (void)load(1u, false, &manifest);
    assert(g_read_count >= 1);
    assert(strcmp(g_paths[0], "/armada/boot/TB322FC/manifest.bin") == 0);

    reset();
    (void)load(2u, false, &manifest);
    assert(g_read_count >= 1);
    assert(strcmp(g_paths[0], "/armada/boot/TB323FU/manifest.bin") == 0);

    reset();
    (void)load(3u, false, &manifest);
    assert(g_read_count >= 1);
    assert(strcmp(g_paths[0], "/armada/boot/TB710FU/manifest.bin") == 0);

    reset();
    (void)load(3u, true, &manifest);
    assert(g_read_count >= 1);
    assert(strcmp(g_paths[0], "/armada/recovery/TB710FU/manifest.bin") == 0);
}

/* A board DTB that does not match the signed digest stops the load before
 * anything is placed. */
static void test_dtb_digest_mismatch(void)
{
    struct kshim_disk_manifest manifest;
    int rc;

    reset();
    g_fail_dtb = 1;
    rc = load(4u, false, &manifest);
    assert(rc != 0);
    assert(g_place_calls == 0);
}

int main(void)
{
    test_elish_normal_paths();
    test_elish_recovery_paths();
    test_unknown_board_reads_nothing();
    test_other_board_paths();
    test_dtb_digest_mismatch();
    printf("boot_disk_load_test PASS\n");
    return 0;
}
