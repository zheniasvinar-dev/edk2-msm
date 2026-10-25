import importlib.util
from pathlib import Path
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
spec=importlib.util.spec_from_file_location('memcheck',ROOT/'scripts/validate-memory-map.py')
module=importlib.util.module_from_spec(spec); spec.loader.exec_module(module)
class MemoryContractTests(unittest.TestCase):
    def test_real_current_pool_matches_resource(self):
        result=module.validate(ROOT)
        self.assertEqual(result['pool_end'],'0x8ff70000')
    def test_original_hardware_assert_regression_is_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder)
            for name in ('Platform/Qualcomm/sm6125/sm6125.dsc','Silicon/Qualcomm/sm6125/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c','Platform/Xiaomi/sm6125/MemoryEvidence.json'):
                path=root/name; path.parent.mkdir(parents=True,exist_ok=True)
                path.write_text((ROOT/name).read_text().replace('PcdUefiMemPoolSize|0x0FF70000','PcdUefiMemPoolSize|0x10000000'))
            with self.assertRaisesRegex(ValueError,'PHIT pool extends'):
                module.validate(root)
if __name__=='__main__': unittest.main()
