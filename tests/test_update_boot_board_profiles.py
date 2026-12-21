import importlib.util
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILDER = ROOT / "system_files/usr/libexec/armada/kshim-build-boot.py"
spec = importlib.util.spec_from_file_location("update_boot_board_profiles", BUILDER)
builder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(builder)

ELDEN_COMPATIBLE = ["lenovo,elden", "qcom,sm8750"]
ELISH_COMPATIBLE = ["xiaomi,elish", "qcom,sm8250"]


def fake_dtb(path, compatible=None):
    """Write a minimal FDT-magic blob; only the header is read by the checks."""
    data = bytearray(16)
    struct.pack_into(">I", data, 0, builder.FDT_MAGIC)
    struct.pack_into(">I", data, 4, len(data))
    Path(path).write_bytes(bytes(data))
    return str(path)


class BoardProfileTable(unittest.TestCase):
    def test_profile_names_and_choices(self):
        self.assertEqual(builder.BOARD_CHOICES, ("TB322FC", "ELISH"))
        self.assertEqual(builder.DEFAULT_BOARD, "TB322FC")
        self.assertEqual(sorted(builder.BOARD_PROFILES),
                         ["ELISH", "TB322FC"])

    def test_tb322fc_profile_values(self):
        profile = builder.board_profile("TB322FC")
        self.assertEqual(profile["required_compatible"],
                         ("lenovo,elden", "qcom,sm8750"))
        self.assertEqual(profile["installed_dtb_rel"],
                         "qcom/sm8750-lenovo-elden.dtb")
        self.assertEqual(profile["forbidden_compatible"], frozenset((
            "lenovo,baldur",
            "lenovo,tb323fu",
            "qcom,sm8850",
            "qcom,canoe",
            "qcom,canoep",
            "qcom,kaanapali",
        )))

    def test_elish_profile_values(self):
        profile = builder.board_profile("ELISH")
        self.assertEqual(profile["required_compatible"],
                         ("xiaomi,elish", "qcom,sm8250"))
        self.assertEqual(profile["installed_dtb_rel"],
                         "qcom/sm8250-xiaomi-elish-csot.dtb")
        self.assertEqual(profile["forbidden_compatible"], frozenset((
            "lenovo,elden",
            "qcom,sm8750",
            "lenovo,baldur",
            "lenovo,tb323fu",
            "qcom,sm8850",
            "qcom,canoe",
            "qcom,canoep",
            "qcom,kaanapali",
        )))

    def test_elish_stock_boot_shape(self):
        # The elish stock boot is a v3 header with a non-zero ramdisk, and
        # its boot partition is 128 MiB (the stock image is exactly that
        # size).  None of these hold for the v4 TB322FC stock boot.
        profile = builder.board_profile("ELISH")
        self.assertEqual(profile["header_version"], 3)
        self.assertEqual(profile["header_size"], 1580)
        self.assertEqual(profile["boot_size"], 134217728)
        self.assertIsNone(profile["stock_ramdisk_size"])

    def test_tb322fc_stock_boot_shape(self):
        profile = builder.board_profile("TB322FC")
        self.assertEqual(profile["header_version"], 4)
        self.assertEqual(profile["header_size"], 1584)
        self.assertEqual(profile["boot_size"], 96 * 1024 * 1024)
        self.assertEqual(profile["stock_ramdisk_size"], 0)

    def test_text_offset_relocation_is_elish_only(self):
        # The packer places a secondary Linux Image at a 2 MiB boundary whose
        # residue matches the base image's text_offset.  The elish stock boot
        # uses 0x80000 while the mainline Image uses 0x0, so the packed copy
        # of the Image has to be relocated; the TB322FC pair already agrees
        # and must stay untouched.
        self.assertTrue(builder.board_profile("ELISH")["relocate_text_offset"])
        self.assertFalse(
            builder.board_profile("TB322FC")["relocate_text_offset"])

    def test_evidence_raw_budget_is_opt_in(self):
        # The 192 MiB budget is derived from the elish XBL memory map, not
        # from a measured loader limit, so it needs an explicit switch and
        # the conservative 128 MiB policy stays the default.
        elish = builder.board_profile("ELISH")
        self.assertEqual(elish["evidence_raw_budget"], 192 * 1024 * 1024)
        self.assertEqual(elish["evidence_raw_profile"],
                         "elish-xbl-256m-evidence")
        self.assertNotIn("evidence_raw_budget",
                         builder.board_profile("TB322FC"))

    def test_raw_budget_selection(self):
        verified = "b428a31dadc5db3f91620c1f4114f5ee7702e34e0789ed9bf84a878a49898f20"
        unknown = "0" * 64
        # The verified .259 stock boot keeps its derived budget.
        known = builder.select_raw_budget(verified, builder.board_profile())
        self.assertEqual(known["profile"], builder.STOCK_PROFILE_KNOWN)
        self.assertEqual(known["max_raw_bytes"], builder.KNOWN_RAW_BUDGET)
        # Every other hash falls back to the conservative policy.
        default = builder.select_raw_budget(unknown, builder.board_profile())
        self.assertEqual(default["profile"], builder.STOCK_PROFILE_DEFAULT)
        self.assertEqual(default["max_raw_bytes"], builder.DEFAULT_RAW_BUDGET)
        # The evidence budget is opt-in and never a measured loader limit.
        evidence = builder.select_raw_budget(
            unknown, builder.board_profile("ELISH"), "xbl-evidence")
        self.assertEqual(evidence["max_raw_bytes"], 192 * 1024 * 1024)
        self.assertEqual(evidence["profile"], "elish-xbl-256m-evidence")
        with self.assertRaises(builder.StageError):
            builder.select_raw_budget(
                unknown, builder.board_profile("TB322FC"), "xbl-evidence")

    def test_default_board_is_tb322fc(self):
        self.assertIs(builder.board_profile(), builder.board_profile("TB322FC"))
        self.assertEqual(builder.board_profile()["required_compatible"],
                         builder.REQUIRED_COMPATIBLE)
        self.assertEqual(builder.board_profile()["forbidden_compatible"],
                         builder.FORBIDDEN_COMPATIBLE)
        self.assertEqual(builder.INSTALLED_ELDEN_DT_REL,
                         builder.board_profile()["installed_dtb_rel"])

    def test_unknown_board_is_rejected(self):
        with self.assertRaises(builder.StageError):
            builder.board_profile("NO_SUCH_BOARD")


class CompatibleChecks(unittest.TestCase):
    def check_names(self, compatible, profile, prefix="dtb:compatible"):
        before = len(builder.CHECKS)
        builder.CHECKS = []
        try:
            builder.check_dtb_compatible(compatible, profile, prefix)
            return [entry["check"] for entry in builder.CHECKS]
        finally:
            builder.CHECKS = builder.CHECKS[:before]

    def test_elish_dtb_passes_elish_profile(self):
        profile = builder.board_profile("ELISH")
        names = self.check_names(ELISH_COMPATIBLE, profile)
        self.assertIn("dtb:compatible-required:xiaomi,elish", names)
        self.assertIn("dtb:compatible-required:qcom,sm8250", names)

    def test_elish_dtb_is_rejected_by_tb322fc_profile(self):
        profile = builder.board_profile("TB322FC")
        with self.assertRaises(builder.StageError) as error:
            self.check_names(ELISH_COMPATIBLE, profile)
        self.assertIn("dtb:compatible-required:lenovo,elden",
                      error.exception.message)

    def test_elden_dtb_is_rejected_by_elish_profile(self):
        profile = builder.board_profile("ELISH")
        with self.assertRaises(builder.StageError) as error:
            self.check_names(ELDEN_COMPATIBLE, profile)
        # The required pairing is checked first, so an Elden device tree is
        # rejected because it is not an elish device tree at all.  The
        # forbidden set covers the remaining foreign fingerprints.
        self.assertIn("dtb:compatible-required:xiaomi,elish",
                      error.exception.message)

    def test_foreign_board_fingerprint_is_forbidden_under_elish_profile(self):
        # A device tree that carries the elish pairing plus another board's
        # fingerprint is rejected by the forbidden set, not by the required
        # one.
        profile = builder.board_profile("ELISH")
        mixed = ELISH_COMPATIBLE + ["lenovo,tb323fu"]
        with self.assertRaises(builder.StageError) as error:
            self.check_names(mixed, profile)
        self.assertIn("dtb:compatible-forbidden:lenovo,tb323fu",
                      error.exception.message)

    def test_default_profile_check_names_are_unchanged(self):
        names = self.check_names(ELDEN_COMPATIBLE, builder.board_profile())
        self.assertEqual(names, [
            "dtb:compatible-required:lenovo,elden",
            "dtb:compatible-required:qcom,sm8750",
            "dtb:compatible-forbidden:lenovo,baldur",
            "dtb:compatible-forbidden:lenovo,tb323fu",
            "dtb:compatible-forbidden:qcom,canoe",
            "dtb:compatible-forbidden:qcom,canoep",
            "dtb:compatible-forbidden:qcom,kaanapali",
            "dtb:compatible-forbidden:qcom,sm8850",
        ])

    def test_build_dtb_rejects_foreign_dtb_under_default_profile(self):
        with tempfile.TemporaryDirectory() as tmp:
            dtb = fake_dtb(os.path.join(tmp, "elish.dtb"))
            original = builder.fdtget_strings
            builder.fdtget_strings = lambda *args, **kwargs: list(ELISH_COMPATIBLE)
            try:
                with self.assertRaises(builder.StageError) as error:
                    builder.build_dtb({"dtb": dtb}, "console=ttyMSM0")
            finally:
                builder.fdtget_strings = original
        self.assertEqual(error.exception.stage, "dtb")
        self.assertIn("dtb:compatible-required:lenovo,elden",
                      error.exception.message)


class InstalledLayoutPaths(unittest.TestCase):
    def make_installed_fixture(self, root, dtb_rel):
        boot = os.path.join(root, "boot")
        fdtdir = os.path.join(boot, "usr/lib/linux")
        os.makedirs(os.path.dirname(os.path.join(fdtdir, dtb_rel)))
        os.makedirs(os.path.join(boot, "loader/entries"))
        os.makedirs(os.path.join(root, "usr/lib/modules"))
        dtb_path = os.path.join(fdtdir, dtb_rel)
        fake_dtb(dtb_path)
        image = os.path.join(boot, "Image")
        initrd = os.path.join(boot, "initrd")
        Path(image).write_bytes(b"kernel")
        Path(initrd).write_bytes(b"initrd")
        bls = os.path.join(boot, "loader/entries/entry.conf")
        options = "root=UUID=root-uuid boot=UUID=boot-uuid ostree=/ostree"
        Path(bls).write_text(
            "linux /boot/Image\ninitrd /boot/initrd\nfdtdir /boot/usr/lib/linux\n"
            "options %s\n" % options, encoding="utf-8")
        result = {
            "deployment_checksum": "deadbeef",
            "bls": "loader/entries/entry.conf",
            "image": "Image",
            "initrd": "initrd",
            "fdtdir": "usr/lib/linux",
            "options": options,
            "filesystem_uuids": {"boot": "boot-uuid", "root": "root-uuid"},
        }
        result_path = os.path.join(root, "installer-result.json")
        Path(result_path).write_text(json.dumps(result), encoding="utf-8")
        return result_path, boot, dtb_path

    def test_installed_dtb_path_follows_the_profile(self):
        with tempfile.TemporaryDirectory() as tmp:
            result, boot, dtb_path = self.make_installed_fixture(
                tmp, "qcom/sm8250-xiaomi-elish-csot.dtb")
            selected, _, _ = builder.resolve_installed_inputs(
                result, boot, board="ELISH")
            self.assertEqual(os.path.realpath(selected["dtb"]),
                             os.path.realpath(dtb_path))

    def test_installed_dtb_path_is_board_specific(self):
        with tempfile.TemporaryDirectory() as tmp:
            result, boot, _ = self.make_installed_fixture(
                tmp, "qcom/sm8250-xiaomi-elish-csot.dtb")
            with self.assertRaises(builder.StageError) as error:
                builder.resolve_installed_inputs(result, boot)
            self.assertIn("installed:dtb-file", error.exception.message)

    def test_installed_dtb_path_default_board(self):
        with tempfile.TemporaryDirectory() as tmp:
            result, boot, dtb_path = self.make_installed_fixture(
                tmp, "qcom/sm8750-lenovo-elden.dtb")
            selected, _, _ = builder.resolve_installed_inputs(result, boot)
            self.assertEqual(os.path.realpath(selected["dtb"]),
                             os.path.realpath(dtb_path))

    def test_installed_dtb_message_does_not_name_a_board(self):
        source = BUILDER.read_text(encoding="utf-8")
        self.assertNotIn("Elden DT escapes the mounted BOOT", source)
        self.assertIn("device tree escapes the mounted BOOT", source)


class CommandLine(unittest.TestCase):
    def run_builder(self, *args):
        return subprocess.run(
            [sys.executable, str(BUILDER)] + list(args),
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

    def test_help_lists_the_board_option(self):
        result = self.run_builder("--help")
        self.assertEqual(result.returncode, 0)
        self.assertIn("--board", result.stdout)
        self.assertIn("TB322FC", result.stdout)
        self.assertIn("ELISH", result.stdout)

    def test_invalid_board_is_rejected(self):
        result = self.run_builder(
            "--board", "NO_SUCH_BOARD",
            "--stock-boot", "/dev/null",
            "--runtime", "/dev/null",
            "--packer", "/dev/null",
            "--unpacker", "/dev/null",
            "--repacker", "/dev/null",
            "--avbtool", "/dev/null",
            "--out", "/tmp/never-created")
        self.assertEqual(result.returncode, 2)
        self.assertIn("--board", result.stderr)

    def test_prepare_script_forwards_the_board_option(self):
        prepare = ROOT / "system_files/usr/libexec/armada/armada-kshim-prepare"
        text = prepare.read_text(encoding="utf-8")
        self.assertIn("--board", text)
        self.assertIn('builder_args+=(--board "$board")', text)


if __name__ == "__main__":
    unittest.main()
