import hashlib
import io
import json
import unittest
from unittest.mock import patch

from ashflor_inventory_stream import scan


class InventoryScanTest(unittest.TestCase):
    def setUp(self):
        self.key = ('person', 'ascendant', 'petal_basic')
        self.stack = {'petal_basic': 7}
        self.db = {
            'users': {'first': {'name': '甲'}, 'person': {}},
            'customSkins': {'xyz': {'label': '星星'}},
            'other': [3, 2.73e-6, None],
            'players': {
                'first': {'extra': {'person': {'inventory': {}}}},
                'person': {'inventory': {'ascendant': self.stack}, 'equippedSkinId': 'xyz'},
            },
        }

    def stream(self):
        return io.StringIO(json.dumps(self.db, ensure_ascii=False, indent=2))

    def test_split_tokens(self):
        expected = json.dumps([self.db['customSkins'], {'person': 'xyz'}],
                              sort_keys=True, separators=(',', ':')).encode()
        for chunk in (1, 3, 7, 29, 1024):
            with patch('ashflor_inventory_stream._CHUNK', chunk):
                self.assertEqual(scan(self.stream(), self.key), 7)
                self.assertEqual(scan(self.stream()), {
                    'users': 2, 'players': 2, 'skins': {
                        'custom': 1, 'equipped': 1, 'sha256': hashlib.sha256(expected).hexdigest()
                    }
                })

    def test_missing_or_invalid_count(self):
        self.stack.clear()
        self.assertEqual(scan(self.stream(), self.key), 0)
        for value in (True, -1, 2**31, 1.5, '7'):
            self.stack['petal_basic'] = value
            with self.assertRaises(ValueError):
                scan(self.stream(), self.key)

    def test_invalid_snapshot_not_backed_up(self):
        valid = self.stream().read()
        for text in (valid[:-1], valid + 'x', '{}', '{"players": [], "users": {}}'):
            with self.assertRaises(ValueError):
                scan(io.StringIO(text))


if __name__ == '__main__':
    unittest.main()
