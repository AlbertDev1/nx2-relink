"""A game started by the console itself, in place of a game installed on it, through kaiHEN's LayeredFS (an experiment): no port.

  python tools/layered.py make <name> [--title ..] [--version ..] [--author ..] [--icon <picture>]
                                                               out/<name>-direct.nro, and build/<name>_lfs/exefs (the game's
                                                               code and stubs), from build/<name>_nsp (made by nxrelink.py make)
  python tools/layered.py install <name> --sd <drive> | --ftp <host[:port]> [--ttx <host>] [--romfs]
                                                               put on the card: /switch/nx2-relink/<name>-direct.nro and
                                                               /nx2-relink/<name>/exefs/; with --romfs, the game's files as well
                                                               (/nx2-relink/<name>/romfs.bin, one file: the card is to be exFAT)

The program (layered/launcher.c) moves the game's code and files into sdmc:/kaihen/contents/<donor>/ and asks the system to start
the donor: the game itself when it is installed, else the title the homebrew menu was started over when it is of the same kind
(Switch or Switch 2), else another installed title of that kind. Nothing of the game is relinked or translated: it runs as on its
console, its own graphics driver, shaders and all. Its saves go where the donor's are (the donor's are copied to the card, read-
only, the first time it is used): kaiHEN's LayeredFS serves code and files, not saves.
A port's folder and this share /nx2-relink/<name>/: the game's files (romfs.bin) are the same file; while the game is in a donor's
place, the port has none (start the program again with B held to put everything back).
"""
import json
import os
import shutil
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))).replace('\\', '/')
sys.path.insert(0, f'{ROOT}/tools')
import build as B  # noqa: E402

MODULES = ['rtld', 'main'] + [f'subsdk{k}' for k in range(10)] + ['sdk']


def work_of(name):
    work = f'{ROOT}/build/{name}_nsp'
    if not os.path.isfile(f'{work}/exefs/main'):
        sys.exit(f'{work}/exefs has no main: make the game first (python nxrelink.py make <dump> --name {name}).')
    info = json.load(open(f'{work}/info.json', encoding='utf-8')) if os.path.isfile(f'{work}/info.json') else {}
    return work, info


def title_id_of(work, info):
    if info.get('title_id'):
        return int(info['title_id'], 16)
    d = open(f'{work}/exefs/main.npdm', 'rb').read()
    aci = struct.unpack_from('<I', d, 0x70)[0]
    return struct.unpack_from('<Q', d, aci + 0x10)[0]


def make(name, shown=None):
    """(What the homebrew menu shows: the game's own name, maker, version and icon, as its dump has them (an NSP always has them; a
    NUP container of the newer kind too), or what is given; the port's own way, tools/build.py.)"""
    work, info = work_of(name)
    shown = {k: v for k, v in (shown or {}).items() if v}
    kind = 2 if info.get('switch2') else 1
    title = title_id_of(work, info)
    d = open(f'{work}/exefs/main.npdm', 'rb').read()
    if d[:4] == b'META' and not d[0x0C] & 1:
        sys.exit(f'{name}: a 32-bit game, which kaiHEN can\'t start in a donor\'s place')
    # the game's code, and a stub for each module name it hasn't (the donor's of that name is then left out)
    lfs = f'{ROOT}/build/{name}_lfs/exefs'
    if os.path.isdir(lfs):
        shutil.rmtree(lfs)
    os.makedirs(lfs)
    have = [m for m in MODULES if os.path.isfile(f'{work}/exefs/{m}')]
    for m in have:
        shutil.copyfile(f'{work}/exefs/{m}', f'{lfs}/{m}')
    stubs = [m for m in MODULES if m not in have]
    for m in stubs:
        open(f'{lfs}/{m}.stub', 'wb').close()
    # the program: layered/launcher.c built for this game
    obj = f'{ROOT}/build/{name}_lfs'
    cflags, _ = B.target_flags('switch2')
    elf = f'{obj}/launcher.elf'
    B.run([B.GCC, *B.ARCH, '-O2', '-Wall', *cflags, f'-DLFS_NAME="{name}"', f'-DLFS_TITLE=0x{title:016x}ull', f'-DLFS_KIND={kind}',
           f'{ROOT}/layered/launcher.c', '-o', elf, f'-specs={B.DKP}/libounce/switch.specs', f'-L{B.DKP}/libounce/lib', '-lnx'])
    nacp = f'{obj}/launcher.nacp'
    named = shown.get('title') or info.get('title') or name
    maker = shown.get('author') or info.get('author')
    author = f'{maker} (nx2-relink direct)' if maker else 'nx2-relink direct'
    B.run([f'{B.DKP}/tools/bin/nacptool', '--create', f'{named} (direct)', author, shown.get('version') or info.get('version') or '0.1', nacp])
    icon = shown.get('icon') or (f'{work}/{info["icon"]}' if info.get('icon') else None)
    if icon and os.path.isfile(icon):  # (made the JPEG of 256 by 256 the homebrew menu shows, as a port's is: tools/icon.py)
        import icon as icons
        open(f'{obj}/icon.jpg', 'wb').write(icons.fit(icon))
        icon = f'{obj}/icon.jpg'
    os.makedirs(f'{ROOT}/out', exist_ok=True)
    nro = f'{ROOT}/out/{name}-direct.nro'
    B.run([f'{B.DKP}/tools/bin/elf2nro', elf, nro, f'--nacp={nacp}'] + ([f'--icon={icon}'] if icon and os.path.isfile(icon) else []))
    print(f'{nro}: {os.path.getsize(nro) >> 10} KB, "{named} (direct)"{", with its icon" if icon and os.path.isfile(icon) else ""}; a {"Switch 2" if kind == 2 else "Switch"} game, {title:016x}')
    print(f'{lfs}: {len(have)} modules ({", ".join(have)}), {sum(os.path.getsize(f"{lfs}/{m}") for m in have) >> 20} MB; '
          f'{len(stubs)} stubs')


def install(name, sd, ftp, ttx, romfs):
    work, info = work_of(name)
    lfs = f'{ROOT}/build/{name}_lfs/exefs'
    nro = f'{ROOT}/out/{name}-direct.nro'
    if not os.path.isfile(nro) or not os.path.isdir(lfs):
        sys.exit(f'{name}: make it first (python tools/layered.py make {name})')
    home = f'/nx2-relink/{name}'
    files = [(nro, f'/switch/nx2-relink/{name}-direct.nro')] + [(f'{lfs}/{n}', f'{home}/exefs/{n}') for n in sorted(os.listdir(lfs))]
    if sd:
        root = sd.rstrip('/\\') + '/'
        if os.path.exists(f'{root}nx2-relink/.layered'):
            sys.exit(f'{root}nx2-relink/.layered is there: a game is in a donor\'s place. Start its program with B held first.')
        for src, dst in files:
            os.makedirs(os.path.dirname(root + dst.lstrip('/')), exist_ok=True)
            shutil.copyfile(src, root + dst.lstrip('/'))
            print(f'  {dst}')
    else:
        import ftplib
        host, _, port = ftp.partition(':')
        f = ftplib.FTP()
        f.connect(host, int(port or 5000), timeout=120)
        f.login()
        if '.layered' in [n.rsplit('/', 1)[-1] for n in f.nlst('/nx2-relink')]:
            sys.exit('/nx2-relink/.layered is there: a game is in a donor\'s place. Start its program with B held first.')
        for d in ['/switch', '/switch/nx2-relink', '/nx2-relink', home, f'{home}/exefs']:
            try:
                f.mkd(d)
            except ftplib.error_perm:
                pass
        for src, dst in files:
            with open(src, 'rb') as s:
                f.storbinary(f'STOR {dst}', s)
            print(f'  {dst}')
        f.quit()
    if not romfs:
        print(f'the game\'s files are not sent (--romfs): {home}/romfs.bin is to be there already, one file (a port\'s install made it so)')
        return
    to = (sd.rstrip('/\\') + home + '/romfs.bin') if sd else f'ttx://{ttx}{home}/romfs.bin' if ttx else f'ftp://{ftp}{home}/romfs.bin'
    import nup as container
    if info.get('switch2'):
        import game2
        ok = container.send_image(game2.image_of(info, print), to, parts=False)
    else:
        src = f'{work}/romfs.bin'
        if not os.path.isfile(src):
            sys.exit(f'{src} isn\'t there')
        if sd:
            shutil.copyfile(src, to)
            ok = os.path.getsize(to) == os.path.getsize(src)
        else:
            f = open(src, 'rb')
            ok = container.send(f, os.path.getsize(src), to, lambda: None)
    print('done' if ok else 'the game\'s files did NOT arrive right')


def main():
    a = sys.argv[1:]

    def opt(flag):
        if flag in a:
            i = a.index(flag)
            v = a[i + 1]
            del a[i:i + 2]
            return v
        return None
    if len(a) >= 2 and a[0] == 'make':
        shown = {k: opt(f'--{k}') for k in ('title', 'version', 'author', 'icon')}
        make(a[1], shown)
    elif len(a) >= 2 and a[0] == 'install':
        sd, ftp, ttx = opt('--sd'), opt('--ftp'), opt('--ttx')
        romfs = '--romfs' in a
        if bool(sd) == bool(ftp):
            sys.exit(__doc__)
        install(a[1], sd, ftp, ttx, romfs)
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
