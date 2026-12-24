# SPDX-License-Identifier: AGPL-3.0-only
"""host/build-mcu-firmware.sh with a fake make and compiler."""
import os
import unittest

from stubs import ScriptCase


class Build(ScriptCase):
    def setUp(self):
        super().setUp()
        self.write("klipper/Makefile")
        self.write("klipper/src/Kconfig")
        self.stub("arm-none-eabi-gcc")

    def make_stub(self, size=20000, extra=""):
        # expands the config like olddefconfig would, then "builds" into OUT
        self.stub("make", f'''for a in "$@"; do case "$a" in
  KCONFIG_CONFIG=*) config=${{a#*=}};; OUT=*) out=${{a#*=}};; olddefconfig) old=1;; esac; done
if [ "${{old:-}}" ]; then
  printf 'CONFIG_MACH_STM32F103=y\\nCONFIG_FLASH_APPLICATION_ADDRESS=0x8000000\\n' >>"$config"
  {extra}
else mkdir -p "$out"; printf '%{size}s' x >"$out/klipper.bin"; fi''')

    def build(self):
        return self.script("host/build-mcu-firmware.sh", "--klipper", f"{self.tmp}/klipper",
                           "--out", f"{self.tmp}/build/klipper.bin")

    def test_builds_without_touching_the_checkout(self):
        self.make_stub()
        run = self.build()
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertIn("klipper-mode on", run.stdout)
        self.assertEqual(os.path.getsize(f"{self.tmp}/build/klipper.bin"), 20000)
        self.assertEqual(sorted(os.listdir(f"{self.tmp}/klipper")), ["Makefile", "src"])

    def test_lost_setting_is_an_error(self):
        self.make_stub(extra='sed -i /SERIAL_BAUD/d "$config"')
        self.assertIn("CONFIG_SERIAL_BAUD=230400", self.build().stderr)

    def test_unlikely_size_is_an_error(self):
        self.make_stub(size=100)
        self.assertIn("unlikely size", self.build().stderr)

    def test_missing_compiler_names_the_packages(self):
        os.remove(os.path.join(self.bin, "arm-none-eabi-gcc"))
        run = self.build()
        self.assertEqual(run.returncode, 1)
        self.assertIn("gcc-arm-none-eabi", run.stderr)


if __name__ == "__main__":
    unittest.main()
