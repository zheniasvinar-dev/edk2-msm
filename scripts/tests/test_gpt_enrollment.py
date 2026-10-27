"""GPT guard must reject layout changes, without comparing persist payload."""
import struct
import uuid
import zlib
import unittest
from laurelctl import assert_gpt_matches,validate_gpt_primary,Refusal


class GptEnrollment(unittest.TestCase):
    def disk(self):
        data=bytearray(34*4096);data[510:512]=b'\x55\xaa'
        h=bytearray(4096);h[:8]=b'EFI PART'
        struct.pack_into('<III',h,8,0x10000,92,0)
        struct.pack_into('<4Q',h,24,1,1000,6,990)
        h[56:72]=uuid.UUID('00a8f150-8c8a-821e-6f6a-27dc41ae86ce').bytes_le
        struct.pack_into('<QIII',h,72,2,32,128,zlib.crc32(data[8192:12288]))
        struct.pack_into('<I',h,16,zlib.crc32(h[:92]));data[4096:8192]=h
        return data

    def checksum(self,data):
        struct.pack_into('<I',data,4096+16,0)
        struct.pack_into('<I',data,4096+16,zlib.crc32(data[4096:4096+92]))

    def test_payload_bookkeeping_does_not_change_enrolled_gpt(self):
        old=self.disk();new=bytearray(old);new[8*4096+1068:8*4096+1072]=b'new!'
        self.assertEqual(assert_gpt_matches(old,new)['first_usable_lba'],6)

    def test_layout_and_disk_identity_changes_are_rejected_even_with_valid_crcs(self):
        old=self.disk()
        for offset in (4096+40,4096+56,8192):
            new=bytearray(old);new[offset]^=1
            struct.pack_into('<I',new,4096+88,zlib.crc32(new[8192:12288]));self.checksum(new)
            with self.assertRaises(Refusal):assert_gpt_matches(old,new)

    def test_corrupt_or_out_of_bounds_metadata_is_rejected(self):
        for offset,value in [(4096,0),(4096+12,0),(4096+80,0xff),(8192,1)]:
            new=self.disk();new[offset]=value
            with self.assertRaises(Refusal):validate_gpt_primary(new)
        with self.assertRaises(Refusal):validate_gpt_primary(self.disk()[:9000])
