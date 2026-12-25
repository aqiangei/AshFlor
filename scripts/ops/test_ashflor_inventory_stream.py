import hashlib
import io
import json
import lzma
from pathlib import Path
import runpy
import sys
import unittest
from unittest.mock import patch

from ashflor_inventory_stream import scan


class InventoryScanTest(unittest.TestCase):
    def setUp(self):
        self.db = {
            'users': {'first': {'name': '甲'}, 'person': {}},
            'customSkins': {'xyz': {'label': '星星'}},
            'other': [3, 2.73e-6, None],
            'players': {
                'first': {'extra': {'person': {'inventory': {}}}},
                'person': {'inventory': {'ascendant': {'petal_basic': 7}}, 'equippedSkinId': 'xyz'},
            },
        }

    def stream(self):
        return io.StringIO(json.dumps(self.db, ensure_ascii=False, indent=2))

    def test_split_tokens(self):
        expected = json.dumps([self.db['customSkins'], {'person': 'xyz'}],
                              sort_keys=True, separators=(',', ':')).encode()
        for chunk in (1, 3, 7, 29, 1024):
            with patch('ashflor_inventory_stream._CHUNK', chunk):
                self.assertEqual(scan(self.stream()), {
                    'users': 2, 'players': 2, 'skins': {
                        'custom': 1, 'equipped': 1, 'sha256': hashlib.sha256(expected).hexdigest()
                    }
                })

    @unittest.skipUnless(sys.platform.startswith('linux'), 'Linux backup service')
    def test_snapshot_integrity_and_bounded_reads(self):
        backup = runpy.run_path(str(Path(__file__).with_name('florr-save-backup.py')))
        raw = self.stream().getvalue().encode()
        output = io.BytesIO()
        with lzma.LZMAFile(output, 'wb', preset=1) as packed:
            digest = backup['read_snapshot'](io.BytesIO(raw), len(raw), packed)
        self.assertEqual(digest, hashlib.sha256(raw).hexdigest())
        info = dict(role='one', source=backup['TARGETS']['one'][2] + '/cpp-state/inventory.json',
                    encoding='xz', status='captured', bytes=len(raw), sha256=digest, **scan(self.stream()))

        def verify(**changes):
            header = json.dumps({**info, **changes}).encode()
            return backup['verify_snapshot']('one', header + bytes([10]) + output.getvalue())

        metadata, compressed = verify()
        self.assertEqual(lzma.decompress(compressed), raw)
        self.assertEqual(metadata, info)
        for invalid in [dict(sha256='0'*64), dict(bytes=len(raw)-1), dict(bytes=len(raw)+1),
                        dict(players=0), dict(skins={}), dict(bytes=backup['MAX_BYTES']+1)]:
            with self.assertRaises(ValueError):
                verify(**invalid)

    def test_invalid_snapshot_not_backed_up(self):
        valid = self.stream().read()
        for text in (valid[:-1], valid + 'x', '{}', '{"players": [], "users": {}}'):
            with self.assertRaises(ValueError):
                scan(io.StringIO(text))


if __name__ == '__main__':
    unittest.main()
