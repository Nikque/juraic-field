"""Check the shared game files in the source tree and in a release."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import sys
import struct
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
RESOURCES = 'JuraicField.app/Contents/Resources/'
MEDIA = ('media/background', 'media/bgm', 'media/fonts')
TABLES = {
    'lv50/ways.bin': (b'LV50WAYS', 48, 'CHECKED_WAYS'),
    'route-tables/default.bin': (b'DV50WAYS', 48, 'CHECKED_DEFAULT'),
    'route-tables/routes.bin': (b'JROUTES2', 8, 'CHECKED_DIGEST'),
}


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def exact(names, expected):
    names = list(names)
    actual = set(names)
    require(len(names) == len(actual), 'Duplicate file name')
    require(actual == expected, f'Missing: {sorted(expected - actual)} Extra: {sorted(actual - expected)}')


def files(root):
    for path in root.rglob('*'):
        require(not path.is_symlink(), f'Unexpected link: {path}')
        if path.is_file():
            yield path.relative_to(root).as_posix()


def manifest(root):
    names = (root / 'tools/release-assets.txt').read_text(encoding='utf8').splitlines()
    expected = set(TABLES) | {'lv50/marks.txt', 'LICENSE'}
    for directory in (*MEDIA, 'licenses', 'route-tables', 'lv50'):
        for name in files(root / directory):
            if directory != 'lv50' or not name.endswith(('.h', '.cpp')):
                expected.add(directory + '/' + name)
    exact(names, expected)
    require(len(names) == 29, 'Expected 29 game assets')
    require(all((root / n).is_file() and (root / n).stat().st_size for n in names), 'Missing or empty asset')
    return names


def digest(data, value=1469598103934665603):
    for b in data:
        value = ((value ^ b) * 1099511628211) & 0xffffffffffffffff
    return value


def check_source(root):
    names = manifest(root)
    weights = {n for n in names if n.endswith('.lbin')}
    require({'lv50/net.lbin', 'lv50/net51.lbin', 'lv50/net51ex.lbin'} == weights
            and 'lv50/net50ex.lbin' not in weights, 'Invalid weight list')
    for listing, width in [('lv50/marks.txt', 16), ('tests/fixtures/weights.sha256', 64)]:
        seen = []
        for row in (root / listing).read_text(encoding='ascii').splitlines():
            mark, name = row.split()
            if width == 16:
                name = 'lv50/' + name
            require(name in weights, f'Unexpected weight: {name}')
            seen.append(name)
            data = (root / name).read_bytes()
            if width == 16:
                # Raw::parse hashes the header last.
                require(data.startswith(b'LV40NLNT') and len(data) > 76, name)
                got = f'{digest(data[76:] + data[:76], 14695981039346656037):016x}'
            else:
                got = hashlib.sha256(data).hexdigest()
            require(got == mark, f'{listing}: mismatch for {name}')
        exact(seen, weights)
    for name, (magic, offset, key) in TABLES.items():
        data = (root / name).read_bytes()
        require(data[:8] == magic and len(data) > offset + 8, name)
        if offset == 48:
            require(struct.unpack_from('<I', data, 8)[0] == 7, f'{name}: expected version 7')
            header = 'lv50/net/way_store.h'
        else:
            require(struct.unpack_from('<QII', data, 16) == (len(data), 3, 3), f'{name}: incomplete')
            header = 'ai/route_tables.h'
        values = re.findall(rf'\b{key} = 0x([0-9a-fA-F]+)ull', (root / header).read_text(encoding='utf8'))
        mark = struct.unpack_from('<Q', data, offset)[0]
        require(len(values) == 1 and int(values[0], 16) == mark == digest(data[offset + 8:]) != 0,
                f'{name}: mismatch for {key}')


def layout(root, system):
    result = {}
    windows = system == 'windows' or (system == 'build' and sys.platform == 'win32')
    for source in manifest(root):
        if windows and source.startswith('media/fonts/'):
            continue
        name = source.removeprefix('media/')
        if system == 'mac' and not name.startswith(('licenses/', 'LICENSE')):
            name = RESOURCES + name
        if system == 'android' and name == 'LICENSE':
            name = 'licenses/LICENSE'
        require(name not in result, name)
        result[name] = root / source
    return result


def check(root, system, entries, read):
    assets = layout(root, system)
    if system == 'android':
        prefix = 'assets/game/'
        entries = list(entries)
        exact((n for n in entries if n.startswith('lib/')), {'lib/arm64-v8a/libmain.so', 'lib/arm64-v8a/libSDL3.so'})
        exact((n for n in entries if n.startswith('assets/')), {prefix + n for n in assets} | {prefix + 'files.txt'})
        digest_all = hashlib.sha256()
        sizes = []
        for name, path in sorted(assets.items()):
            data = path.read_bytes()
            require(read(prefix + name) == data, name)
            digest_all.update(name.encode() + b'\0' + data)
            sizes.append(f'{name} {len(data)}\n')
        cmake = (root / 'CMakeLists.txt').read_text(encoding='utf8')
        version = re.search(r'project\(juraic_field VERSION ([0-9.]+)', cmake)[1]
        index = f'version {version}\ndigest {digest_all.hexdigest()}\n' + ''.join(sizes)
        require(read(prefix + 'files.txt') == index.encode(), 'Invalid Android files.txt')
        return

    if system == 'build':
        folders = {n.partition('/')[0] for n in assets} | {'fonts'}
        entries = [n for n in entries if n.partition('/')[0] in folders or n.lower().endswith('.dll')]
        extra = set()
    else:
        extra = {'config.ini', 'README.md', 'README.en.md', 'CHANGELOG.md', 'GENERATOR.md', 'GENERATOR.en.md'}
        extra.update('examples/' + n for n in files(root / 'examples'))
        if system == 'mac':
            extra.update({'random_19_chain', 'JuraicField.app/Contents/MacOS/JuraicField',
                          'JuraicField.app/Contents/Info.plist', 'JuraicField.app/Contents/_CodeSignature/CodeResources'})
        else:
            extra.update({'URL_FORMATS.md', 'BUILDING.md', 'BUILDING.en.md', 'media/README.md',
                          'docs/changes-since-0.9.7.md'})
            if system == 'windows':
                extra.update({'JuraicField.exe', 'JuraicFieldGenerator.exe', 'random_19_chain.exe',
                              'GUI_README.md', 'GUI_README.en.md', 'BENCHMARK.md', 'run.cmd', 'はじめに.txt'})
            else:
                extra.update({'JuraicField', 'random_19_chain'})
    exact(entries, set(assets) | extra)
    for name, path in assets.items():
        require(read(name) == path.read_bytes(), f'{name} differs from source')


def check_zip(root, system, archive):
    entries = []
    for item in archive.infolist():
        require((item.external_attr >> 16) & 0o170000 != 0o120000, f'Unexpected link: {item.filename}')
        if not item.is_dir():
            entries.append(item.filename)
    check(root, system, entries, archive.read)


def check_folder(root, system, folder):
    check(root, system, files(folder), lambda n: (folder / n).read_bytes())


def copy_assets(root, folder, system='build'):
    for name, path in layout(root, system).items():
        target = folder / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, target)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('mode', choices=['source', 'copy', 'build', 'windows', 'linux', 'mac', 'android'])
    parser.add_argument('path', nargs='?', type=Path)
    args = parser.parse_args()
    if args.mode == 'source':
        check_source(ROOT)
    elif not args.path:
        parser.error('Supply a folder or APK')
    elif args.mode == 'copy':
        copy_assets(ROOT, args.path)
    elif args.mode == 'android' or args.path.is_file():
        with ZipFile(args.path) as archive:
            check_zip(ROOT, args.mode, archive)
    else:
        check_folder(ROOT, args.mode, args.path)
