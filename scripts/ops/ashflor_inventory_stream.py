"""Incrementally decode the game's atomic JSON snapshot, one table row at a time."""
import hashlib
import json
import re

_CHUNK = 512 * 1024
_WS = re.compile(r'[ \t\r\n]*')


class Reader:
    def __init__(self, stream):
        self.stream = stream
        self.decoder = json.JSONDecoder()
        self.buf = ''
        self.pos = 0
        self.eof = False

    def fill(self):
        chunk = self.stream.read(_CHUNK)
        self.eof = not chunk
        self.buf = self.buf[self.pos:] + chunk
        self.pos = 0
        return not self.eof

    def peek(self):
        while True:
            self.pos = _WS.match(self.buf, self.pos).end()
            if self.pos < len(self.buf):
                return self.buf[self.pos]
            if self.eof or not self.fill():
                return ''

    def take(self, expected):
        if self.peek() != expected:
            raise ValueError('invalid snapshot delimiter')
        self.pos += 1

    def value(self):
        self.peek()
        while True:
            try:
                value, end = self.decoder.raw_decode(self.buf, self.pos)
            except json.JSONDecodeError:
                if self.eof:
                    raise
                self.fill()
                continue
            # A numeric token may end at a read boundary or before an
            # incomplete exponent. Require a delimiter before committing it.
            if not self.eof and (end == len(self.buf) or self.buf[end] in '.eE'):
                self.fill()
                continue
            self.pos = end
            return value

    def keys(self):
        self.take('{')
        if self.peek() != '}':
            while True:
                key = self.value()
                if not isinstance(key, str):
                    raise ValueError('invalid key')
                self.take(':')
                yield key
                if self.peek() == '}':
                    break
                self.take(',')
        self.take('}')


def scan(stream, lookup=None):
    reader = Reader(stream)
    seen = set()
    counts = {}
    catalog, equipped = {}, {}
    result = 0
    for table in reader.keys():
        if table in seen:
            raise ValueError('duplicate table')
        seen.add(table)
        if table == 'customSkins' and lookup is None:
            catalog = reader.value()
            if not isinstance(catalog, dict):
                raise ValueError('invalid skin catalog')
        elif table in ('players', 'users') or reader.peek() == '{':
            count = 0
            for key in reader.keys():
                row = reader.value()
                count += 1
                if table != 'players':
                    continue
                if lookup is not None:
                    account, tier, item = lookup
                    if key == account:
                        result = row.get('inventory', {}).get(tier, {}).get(item, 0)
                        if type(result) is not int or not 0 <= result <= 2147483647:
                            raise ValueError('invalid stored count')
                        return result
                elif isinstance(row, dict) and row.get('equippedSkinId'):
                    equipped[key] = row['equippedSkinId']
            counts[table] = count
        else:
            reader.value()
    if reader.peek() or not {'users', 'players'} <= counts.keys():
        raise ValueError('invalid snapshot')
    if lookup is not None:
        return result
    data = json.dumps([catalog, equipped], sort_keys=True, separators=(',', ':')).encode()
    return dict(users=counts['users'], players=counts['players'],
                skins=dict(custom=len(catalog), equipped=len(equipped),
                           sha256=hashlib.sha256(data).hexdigest()))
