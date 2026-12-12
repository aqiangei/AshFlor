#!/usr/bin/python3
"""Forced SSH command. Its only output is one persisted stack count."""
import io
from ashflor_inventory_stream import scan
import os
import re
import stat
import subprocess
import sys
from pathlib import Path

def main():
    role = sys.argv[1]
    instance, gate = {
        '1': ('florrclone', '/var/www/florrclone-maintenance/enabled'),
        '2': ('florr-fresh', '/var/www/ashflor-direct-maintenance/enabled'),
        '3': ('florr-third', '/var/lib/florr-third/maintenance/enabled'),
    }[role]
    match = re.fullmatch(
        r"count ([A-Za-z0-9_-]{1,128}) (permanent_hyper|ascendant) (petal_[a-z0-9_+]{1,100})",
        os.environ.get('SSH_ORIGINAL_COMMAND', ''))
    if not match:
        raise ValueError("unsupported request")
    account, tier, item = match.groups()
    source = f'/var/lib/{instance}/cpp-state/inventory.json'
    def get_pid():
        if os.path.lexists(gate) or os.path.lexists(f'/var/lib/{instance}/deploy.lock'):
            raise ValueError('maintenance')
        pid = subprocess.check_output(['systemctl','show','-p','MainPID','--value',instance],
                                      timeout=5,text=True).strip()
        if not pid.isdecimal() or int(pid) <= 0:
            raise ValueError('game offline')
        process = Path('/proc') / pid
        argv = (process / 'cmdline').read_bytes().split(b'\0')
        if (b'--db', source.encode()) not in zip(argv,argv[1:]):
            raise ValueError('save path mismatch')
        if any(entry.startswith(b'FLIX_AUTHORITY_MODULE=') and entry.split(b'=',1)[1]
               for entry in (process/'environ').read_bytes().split(b'\0')):
            raise ValueError('shared storage')
        return pid

    os.nice(8)
    import fcntl
    lock = os.open('/run/ashflor-count.lock', os.O_CREAT | os.O_RDONLY | os.O_NOFOLLOW, 0o600)
    fcntl.flock(lock, fcntl.LOCK_EX)
    before=get_pid()
    with os.fdopen(os.open(source, os.O_RDONLY | os.O_NOFOLLOW), 'rb') as f:
        info=os.fstat(f.fileno())
        if not stat.S_ISREG(info.st_mode) or not 0 < info.st_size <= 256*1024**2:
            raise ValueError('invalid file')
        with io.TextIOWrapper(f, encoding='utf-8') as stream:
            count = scan(stream, (account, tier, item))
    if get_pid()!=before:
        raise ValueError('service switched')
    print(count)

if __name__=='__main__':
    try:
        main()
    except Exception:
        sys.exit('persisted count unavailable')
