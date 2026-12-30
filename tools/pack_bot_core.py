#!/usr/bin/env python3
"""The built-in bot's program for the exe (S. 23.12): assets/kore/core/*.bin.

  python3 tools/pack_bot_core.py <uOK210> <uAthena>

common.bin   uOK210 as it runs under every system: openkore.pl, src, tables, fields, control, our plugins
win32.bin    start.exe (Perl) and XSTools.dll of uOK210
linux-*.bin / macos-*.bin   a perl with its modules, made by tools/build_bot_perl.sh and packed with
             python3 tools/pack_bot_core.py --dir <folder> <name>

A file is "BRBOT1\\n", u32le unpacked size, zlib. Unpacked: u16le path length, path, u8 executable, u32le size, bytes.
Rerun after a change of uOK210 or of the server's item names. A fresh clone of uOK210 has no
tables/portalsLOS.txt (made by a run, not in git): take it from the last common.bin, or every bot counts it anew. src/bot/BotCore.cpp unpacks them.
"""
import gzip, io, os, re, struct, sys, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'assets', 'kore', 'core')
PLUGINS = ['macro', 'profiles', 'breakTime', 'busCommands.pl', 'busFollow.pl', 'busParty.pl', 'wait4party.pl']


def write(name, files):
    raw = bytearray()
    for path in sorted(files):
        data, run = files[path]
        p = path.encode('utf-8')
        raw += struct.pack('<H', len(p)) + p + struct.pack('<BI', run, len(data)) + data
    os.makedirs(OUT, exist_ok=True)
    packed = b'BRBOT1\n' + struct.pack('<I', len(raw)) + zlib.compress(bytes(raw), 9)
    with open(os.path.join(OUT, name), 'wb') as f:
        f.write(packed)
    print(f'{name}: {len(files)} files, {len(raw) / 1e6:.1f} MB -> {len(packed) / 1e6:.2f} MB')


def read(path):
    with open(path, 'rb') as f:
        return f.read()


def gz(data):  # the bot reads .fld.gz as it is; no time stamp, so that the same input gives the same file
    b = io.BytesIO()
    with gzip.GzipFile('', 'wb', 9, b, mtime=0) as g:
        g.write(data)
    return b.getvalue()


def items(kore, server):
    """The bot's item names with those of our server in place: rules picked in the window name items as the server does."""
    names = {}
    for l in read(os.path.join(kore, 'tables', 'items.txt')).decode('utf-8-sig').splitlines():
        m = re.match(r'(\d+)#([^#]*)#', l)
        if m:
            names[int(m[1])] = m[2]
    for f in ('item_db.txt', 'item_db2.txt'):
        for l in read(os.path.join(server, 'db', f)).decode('utf-8', 'replace').splitlines():
            m = re.match(r'(\d+),[^,]*,([^,]+),', l)
            if m:
                names[int(m[1])] = m[2].strip()
    return ''.join(f'{i}#{names[i]}#\n' for i in sorted(names)).encode('utf-8')


def common(kore, server):
    files = {'openkore.pl': (read(kore + '/openkore.pl'), 0), 'LICENSE.TXT': (read(kore + '/LICENSE.TXT'), 0)}

    def tree(sub, keep=lambda rel: True, into=lambda rel, d: (rel, d)):
        for d, _, fs in os.walk(os.path.join(kore, sub)):
            for f in fs:
                rel = os.path.relpath(os.path.join(d, f), kore).replace(os.sep, '/')
                if keep(rel):
                    r, data = into(rel, read(os.path.join(kore, rel)))
                    files[r] = (data, 0)

    skip = re.compile(r'src/(Poseidon/(?!Client)|auto/|scons|test/|doc/|build/|po/(?!.*\.mo$)|Interface/(Wx|Tk|Vx|Win32))'
                      r'|(^|/)Distfiles$')
    tree('src', lambda r: not skip.search(r))
    tree('fields', lambda r: r.endswith('.fld'), lambda r, d: (r + '.gz', gz(d)))
    # the tables of this server only: the common ones and the English names on top
    tree('tables', lambda r: r.count('/') == 1 or r.startswith('tables/translated/'))
    tree('control', lambda r: r.endswith('.txt'))
    for p in PLUGINS:
        if os.path.isdir(os.path.join(kore, 'plugins', p)):
            tree('plugins/' + p)
        else:
            files['plugins/' + p] = (read(os.path.join(kore, 'plugins', p)), 0)
    files['tables/BornRok/items.txt'] = (items(kore, server), 0)
    s = files['tables/servers.txt'][0]
    want = b'addTableFolders translated/kRO_english'
    assert s.count(want) == 1, 'servers.txt: addTableFolders'
    files['tables/servers.txt'] = (s.replace(want, b'addTableFolders BornRok;translated/kRO_english'), 0)
    write('common.bin', files)
    dll = (read(os.path.join(kore, 'XSTools.dll')), 1)
    # The Perl inside start.exe did not load the .dll from beside itself; in src/auto/XSTools, the first place XSLoader
    # looks at, it does (S., Windows 11, 23.12).
    write('win32.bin', {'start.exe': (read(os.path.join(kore, 'start.exe')), 1), 'XSTools.dll': dll,
                        'src/auto/XSTools/XSTools.dll': dll})


if __name__ == '__main__':
    if len(sys.argv) == 4 and sys.argv[1] == '--dir':
        files = {}
        for d, _, fs in os.walk(sys.argv[2]):
            for f in fs:
                p = os.path.join(d, f)
                files[os.path.relpath(p, sys.argv[2])] = (read(p), int(os.access(p, os.X_OK)))
        write(sys.argv[3], files)
    elif len(sys.argv) == 3:
        common(sys.argv[1], sys.argv[2])
    else:
        sys.exit(__doc__)
