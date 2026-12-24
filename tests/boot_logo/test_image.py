# SPDX-License-Identifier: AGPL-3.0-only
import struct
import unittest

import fakeflash as fake
from fakeflash import image

AT = image.KERNEL_AT + fake.LOGO_AT


class Find(unittest.TestCase):
    def assert_refused(self, area, message):
        with self.assertRaisesRegex(image.Refused, message):
            image.inspect(area)

    def test_finds_the_logo(self):
        self.assertEqual(image.inspect(fake.area()), fake.LOGO_AT)

    def test_address_with_positive_low_half(self):
        data = fake.kernel(address=fake.LOAD + 0x21000)
        self.assertEqual(image.inspect(fake.area(data)), 0x21000)

    def test_refusals(self):
        self.assert_refused(fake.area(fake.kernel(copies=0)), "not found")
        self.assert_refused(fake.area(fake.kernel(copies=2)), "found 2 times")
        self.assert_refused(fake.area(fake.kernel(address=fake.LOAD + fake.KERNEL_SIZE - 16)), "outside")
        self.assert_refused(fake.area(fake.kernel(address=fake.LOAD - 4096)), "outside")
        self.assert_refused(fake.area(fake.kernel(address=fake.LOAD + fake.LOGO_AT + 2)), "not aligned")
        self.assert_refused(fake.area(fake.kernel(address=fake.LOAD + fake.CODE_AT)), "overlap")
        self.assert_refused(fake.area(fake.kernel(address=fake.LOAD)), "overlap")
        self.assert_refused(fake.area(magic=0x12345678), "magic")

    def test_logo_in_the_header_block(self):
        data = fake.kernel(address=fake.LOAD, code_at=0x40000, logo_at=0)
        self.assert_refused(fake.area(data), "shares a disk block")

    def test_bad_checksums(self):
        for offset, message in ((image.HEADER_AT + 40, "header"), (AT, "checksum of the kernel is wrong")):
            area = bytearray(fake.area())
            area[offset] ^= 1
            self.assert_refused(bytes(area), message)

    def test_kernel_too_long(self):
        area = bytearray(fake.area())
        area[image.HEADER_AT + 12:image.HEADER_AT + 16] = struct.pack(">I", image.SPARE.start)
        area[image.HEADER_AT + 4:image.HEADER_AT + 8] = bytes(4)
        header = area[image.HEADER_AT:image.KERNEL_AT]
        area[image.HEADER_AT + 4:image.HEADER_AT + 8] = struct.pack(">I", image.crc(bytes(header)))
        self.assert_refused(bytes(area), "does not fit")

    def test_spare(self):
        self.assertTrue(image.has_spare(fake.area()))
        self.assertFalse(image.has_spare(fake.area(spare=False)))


class Replace(unittest.TestCase):
    def setUp(self):
        self.old = fake.area()
        self.new = image.with_picture(self.old, fake.LOGO_AT, fake.OTHER)

    def test_only_picture_and_checksums_change(self):
        changed = {i - image.HEADER_AT for i in range(0x2000) if self.old[i] != self.new[i]}
        self.assertTrue(changed and changed <= {4, 5, 6, 7, 24, 25, 26, 27}, changed)
        end = AT + image.LOGO_SIZE
        self.assertEqual(self.old[0x2000:AT], self.new[0x2000:AT])
        self.assertEqual(self.new[AT:end], fake.OTHER)
        self.assertEqual(self.old[end:], self.new[end:])

    def test_result_is_valid(self):
        self.assertEqual(image.inspect(self.new), fake.LOGO_AT)

    def test_same_picture_changes_nothing(self):
        self.assertEqual(image.with_picture(self.old, fake.LOGO_AT, fake.PICTURE), self.old)

    def test_restore(self):
        self.assertEqual(image.restored(self.new, self.old)[0], self.old)

    def test_restore_after_interrupted_write(self):
        broken = bytearray(self.old)
        broken[AT:AT + 8192] = self.new[AT:AT + 8192]
        self.assertEqual(image.restored(bytes(broken), self.old)[0], self.old)

    def test_restore_refuses_another_kernel(self):
        other = fake.area(fake.kernel(filler=b"\x77"))
        for current in (other, fake.area(fake.kernel(address=fake.LOAD + 0x21000)), bytes(image.AREA_SIZE)):
            with self.assertRaisesRegex(image.Refused, "another kernel"):
                image.restored(current, self.old)


class Picture(unittest.TestCase):
    def test_shipped_img_is_the_converted_png(self):
        try:
            import PIL  # noqa: F401
        except ImportError:
            self.skipTest("Pillow is not installed")
        import boot_logo
        folder = fake.REPO / "printer/boot-logo"
        self.assertEqual(boot_logo.convert_picture(folder / "a3.png"), (folder / "a3.img").read_bytes())


if __name__ == "__main__":
    unittest.main()
