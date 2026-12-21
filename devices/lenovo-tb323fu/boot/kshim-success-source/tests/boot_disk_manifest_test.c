/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * boot_disk_manifest_test.c
 *
 * Host tests for the ARMADA_BOOT boot manifest verifier
 * (src/core/boot_disk_manifest.c).
 *
 * The verifier is the production file, linked against the same BearSSL tree
 * the runtime build uses, and the fixture is a real 160-byte manifest wire
 * image for the elish board id 4 with a genuine ECDSA-P256 signature (see
 * tests/include/armada_disk_boot_fixture.h).
 *
 * The board id whitelist is the subject of these tests: every registered
 * disk-boot board must pass the whitelist and only then fail the board
 * match, and an unregistered id must be refused before anything else.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "boot_disk_manifest.h"
#include "device_info.h"

#include "armada_disk_boot_fixture.h"

static void test_elish_manifest_verifies(void)
{
    struct kshim_disk_manifest out;

    memset(&out, 0xAA, sizeof(out));
    assert(kshim_disk_manifest_verify(armada_fixture_manifest,
                                      armada_fixture_signature,
                                      sizeof(armada_fixture_signature),
                                      armada_fixture_public_key,
                                      ARMADA_FIXTURE_BOARD, &out) == 0);

    /* The verified record carries the signed sizes and digests. */
    assert(out.kernel_bytes == ARMADA_FIXTURE_KERNEL_BYTES);
    assert(out.initrd_bytes == ARMADA_FIXTURE_INITRD_BYTES);
    assert(out.dtb_bytes == ARMADA_FIXTURE_DTB_BYTES);
    assert(memcmp(out.kernel_sha256, armada_fixture_manifest + 40, 32) == 0);
    assert(memcmp(out.initrd_sha256, armada_fixture_manifest + 72, 32) == 0);
    assert(memcmp(out.dtb_sha256, armada_fixture_manifest + 104, 32) == 0);
}

/* The board whitelist: a registered disk-boot board id passes the whitelist
 * and then fails the board match (5); an unregistered id is refused
 * outright (2), before any other check. */
static void test_board_whitelist(void)
{
    struct kshim_disk_manifest out;

    assert(kshim_disk_manifest_verify(armada_fixture_manifest,
                                      armada_fixture_signature,
                                      sizeof(armada_fixture_signature),
                                      armada_fixture_public_key,
                                      1u, &out) == 5);
    assert(kshim_disk_manifest_verify(armada_fixture_manifest,
                                      armada_fixture_signature,
                                      sizeof(armada_fixture_signature),
                                      armada_fixture_public_key,
                                      2u, &out) == 5);
    assert(kshim_disk_manifest_verify(armada_fixture_manifest,
                                      armada_fixture_signature,
                                      sizeof(armada_fixture_signature),
                                      armada_fixture_public_key,
                                      3u, &out) == 5);

    /* UNKNOWN and any unregistered id are refused. */
    assert(kshim_disk_manifest_verify(armada_fixture_manifest,
                                      armada_fixture_signature,
                                      sizeof(armada_fixture_signature),
                                      armada_fixture_public_key,
                                      0u, &out) == 2);
    assert(kshim_disk_manifest_verify(armada_fixture_manifest,
                                      armada_fixture_signature,
                                      sizeof(armada_fixture_signature),
                                      armada_fixture_public_key,
                                      5u, &out) == 2);
    assert(kshim_disk_manifest_verify(armada_fixture_manifest,
                                      armada_fixture_signature,
                                      sizeof(armada_fixture_signature),
                                      armada_fixture_public_key,
                                      0xffffffffu, &out) == 2);
}

/* The whitelist and the native board ids must agree: every board with the
 * ARMADA_BOOT disk boot is a whitelisted manifest board id. */
static void test_whitelist_matches_disk_boot_boards(void)
{
    struct kshim_disk_manifest out;
    unsigned id;

    assert(device_board_has_disk_boot(DEVICE_BOARD_ELISH));
    assert((uint32_t)DEVICE_BOARD_ELISH == ARMADA_FIXTURE_BOARD);

    for (id = 1u; id <= 4u; ++id) {
        /* Whitelisted: the board match is what fails, never the whitelist. */
        assert(kshim_disk_manifest_verify(armada_fixture_manifest,
                                          armada_fixture_signature,
                                          sizeof(armada_fixture_signature),
                                          armada_fixture_public_key,
                                          id, &out) != 2);
    }
    for (id = 5u; id <= 8u; ++id) {
        assert(kshim_disk_manifest_verify(armada_fixture_manifest,
                                          armada_fixture_signature,
                                          sizeof(armada_fixture_signature),
                                          armada_fixture_public_key,
                                          id, &out) == 2);
    }
}

/* The structural checks in front of the signature verification stay in
 * place for the elish board id. */
static void test_structural_rejections(void)
{
    struct kshim_disk_manifest out;
    uint8_t manifest[KSHIM_DISK_MANIFEST_WIRE_BYTES];
    uint8_t key[65];
    uint8_t signature[72];

    memcpy(manifest, armada_fixture_manifest, sizeof(manifest));
    memcpy(key, armada_fixture_public_key, sizeof(key));
    memcpy(signature, armada_fixture_signature, sizeof(armada_fixture_signature));

    /* A tampered manifest no longer matches the signature.  The digest area
     * is used, so every structural check still passes. */
    memcpy(manifest, armada_fixture_manifest, sizeof(manifest));
    manifest[40] ^= 0x01u;
    assert(kshim_disk_manifest_verify(manifest, signature,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, &out) == 14);

    /* A different key does not verify the fixture. */
    memcpy(key, armada_fixture_public_key, sizeof(key));
    key[10] ^= 0x01u;
    assert(kshim_disk_manifest_verify(armada_fixture_manifest, signature,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, &out) == 14);

    /* A bad magic is refused before the signature. */
    memcpy(manifest, armada_fixture_manifest, sizeof(manifest));
    manifest[0] = 'X';
    assert(kshim_disk_manifest_verify(manifest, signature,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, &out) == 3);

    /* An unknown version is refused. */
    memcpy(manifest, armada_fixture_manifest, sizeof(manifest));
    manifest[8] = 0x02u;
    assert(kshim_disk_manifest_verify(manifest, signature,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, &out) == 4);

    /* A zero payload size is refused. */
    memcpy(manifest, armada_fixture_manifest, sizeof(manifest));
    memset(manifest + 16, 0, 8);
    assert(kshim_disk_manifest_verify(manifest, signature,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, &out) == 6);

    /* A dirty reserved tail is refused. */
    memcpy(manifest, armada_fixture_manifest, sizeof(manifest));
    manifest[159] = 0x01u;
    assert(kshim_disk_manifest_verify(manifest, signature,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, &out) == 9);

    /* A public key that is not an uncompressed point is refused. */
    memcpy(key, armada_fixture_public_key, sizeof(key));
    key[0] = 0x02u;
    assert(kshim_disk_manifest_verify(armada_fixture_manifest, signature,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, &out) == 10);

    /* A truncated signature is refused. */
    memcpy(key, armada_fixture_public_key, sizeof(key));
    assert(kshim_disk_manifest_verify(armada_fixture_manifest, signature, 4u,
                                      armada_fixture_public_key,
                                      ARMADA_FIXTURE_BOARD, &out) == 11);

    /* A signature that is not a DER sequence is refused. */
    memcpy(key, armada_fixture_public_key, sizeof(key));
    memcpy(signature, armada_fixture_signature,
           sizeof(armada_fixture_signature));
    signature[0] = 0x31u;
    assert(kshim_disk_manifest_verify(armada_fixture_manifest, signature,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, &out) == 12);

    /* A DER length that does not match the signature size is refused. */
    memcpy(key, armada_fixture_public_key, sizeof(key));
    memcpy(signature, armada_fixture_signature,
           sizeof(armada_fixture_signature));
    signature[1] = (uint8_t)(signature[1] + 1u);
    assert(kshim_disk_manifest_verify(armada_fixture_manifest, signature,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, &out) == 13);

    /* NULL arguments are refused. */
    memcpy(key, armada_fixture_public_key, sizeof(key));
    memcpy(signature, armada_fixture_signature, sizeof(armada_fixture_signature));
    assert(kshim_disk_manifest_verify(NULL, signature,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, &out) == 1);
    assert(kshim_disk_manifest_verify(armada_fixture_manifest, NULL,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, &out) == 1);
    assert(kshim_disk_manifest_verify(armada_fixture_manifest, signature,
                                      sizeof(armada_fixture_signature), NULL,
                                      ARMADA_FIXTURE_BOARD, &out) == 1);
    assert(kshim_disk_manifest_verify(armada_fixture_manifest, signature,
                                      sizeof(armada_fixture_signature), key,
                                      ARMADA_FIXTURE_BOARD, NULL) == 1);
}

int main(void)
{
    test_elish_manifest_verifies();
    test_board_whitelist();
    test_whitelist_matches_disk_boot_boards();
    test_structural_rejections();
    printf("boot_disk_manifest_test PASS\n");
    return 0;
}
