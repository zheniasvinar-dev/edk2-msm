"""Corrupt/skip sparse chunks must never be accepted for the Windows volume."""
import hashlib
import importlib.util
import io
from pathlib import Path
import struct
import unittest
import zlib

spec=importlib.util.spec_from_file_location('sparse',Path(__file__).parents[1]/'prepare-windows-sparse.py')
sparse=importlib.util.module_from_spec(spec);spec.loader.exec_module(sparse)


class WindowsSparse(unittest.TestCase):
    def setUp(self):
        self.data=b'A'*4096+b'ABCD'*1024+bytes(8192)
        self.digest=hashlib.sha256(self.data).hexdigest()
        header=struct.pack('<I4H4I',sparse.MAGIC,1,0,28,12,4096,4,4,zlib.crc32(self.data))
        self.packed=header+struct.pack('<2H2I',sparse.RAW,0,1,4108)+b'A'*4096
        self.packed+=struct.pack('<2H2I',sparse.FILL,0,1,16)+b'ABCD'
        self.packed+=struct.pack('<2H2I',sparse.SKIP,0,2,12)
        self.packed+=struct.pack('<2H2I',sparse.CRC,0,0,16)+struct.pack('<I',zlib.crc32(self.data))

    def normalize(self,data,digest=None):
        output=io.BytesIO()
        result=sparse.normalize(io.BytesIO(data),output,len(self.data),digest or self.digest)
        return result,output.getvalue()

    def test_zero_fill_is_explicit_and_idempotent(self):
        result,output=self.normalize(self.packed)
        self.assertEqual(result['chunks']['skip_converted_to_zero_fill'],1)
        again,duplicate=self.normalize(output)
        self.assertEqual(again['chunks']['skip_converted_to_zero_fill'],0)
        self.assertEqual(duplicate,output)
        self.assertEqual(result['expanded_sha256'],self.digest)

    def test_all_truncations_and_trailing_data_fail(self):
        for length in range(len(self.packed)):
            with self.assertRaises(ValueError):self.normalize(self.packed[:length])
        with self.assertRaises(ValueError):self.normalize(self.packed+b'!')

    def test_wrong_hash_crc_geometry_type_and_overflow_fail(self):
        for offset,value in [(0,0),(12,512),(16,3),(28,0),(32,0xffffffff),(40,0x55),
                             (len(self.packed)-1,0xff)]:
            broken=bytearray(self.packed)
            if offset in (28,40,len(self.packed)-1):broken[offset]=value
            else:struct.pack_into('<I',broken,offset,value)
            with self.assertRaises(ValueError):self.normalize(broken)
        with self.assertRaises(ValueError):self.normalize(self.packed,'0'*64)
