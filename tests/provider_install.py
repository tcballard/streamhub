#!/usr/bin/env python3
"""Exercise local installation, sharing and rollback without touching the real prefix."""
import argparse
import configparser
import io
import json
from pathlib import Path
import runpy
import shlex
import shutil
import tarfile
import xml.etree.ElementTree as ET
import subprocess as sp
import tempfile

root = Path(__file__).resolve().parents[1]
args = argparse.ArgumentParser(description=__doc__)
args.add_argument('build', type=Path)
args.add_argument('--gst-packages', type=Path)
if not __debug__:
    args.error('Python assertions must be enabled')
data = args.parse_args()
with tempfile.TemporaryDirectory() as d:
    home = Path(d)
    env = dict(PATH='/usr/bin:/bin', HOME=d, TMPDIR=d, LC_ALL='C.UTF-8',
               XDG_DATA_DIRS=str(home/'system'))
    package = home/'stage'
    prefix = home/'.local'
    app = prefix/'share/applications/org.omarchy.streamhub-youtube.desktop'
    icons = prefix/'share/icons/hicolor/scalable/apps'
    hub = app.parent/'streamhub.desktop'
    hub_icon = icons/'streamhub.svg'
    existing = prefix/'bin/streamhub'
    existing.parent.mkdir(parents=True)
    existing.write_bytes(b'previous')
    existing.chmod(0o711)
    unrelated = prefix/'share/applications/YouTube.desktop'
    unrelated.parent.mkdir(parents=True)
    unrelated.write_bytes(b'unrelated desktop')
    sp.run([root/'bin/provider-apps','stage','--build',data.build,'--out',package], env=env, check=True)
    sp.run(['sha256sum','--quiet','-c','SHA256SUMS'], cwd=package, env=env, check=True)
    sp.run(['desktop-file-validate',*sorted((package/'share/applications').glob('*.desktop'))], env=env, check=True)
    # Exercise the real early-exit probes on native binaries too. The TV
    # installer must recognize the same launcher usage string under QEMU.
    runpy.run_path(str(package/'provider-apps'))['tv_runtime']()

    def command(*cmd, fail=False, reason=None):
        r = sp.run([package/'provider-apps', *cmd], env=env, text=True, capture_output=True, timeout=6)
        assert bool(r.returncode) == fail, (r.stdout,r.stderr)
        if reason:
            assert reason in r.stderr, r.stderr
        return None if fail else r.stdout.splitlines()[0].split()[-1]

    command('install','--launchers-only',fail=True)
    assert existing.read_bytes() == b'previous'
    code = command('install')
    assert code.startswith('update-') and app.is_file()
    assert hub.read_bytes() == (root/'share/streamhub.desktop').read_bytes()
    assert b"Exec=streamhub-open --hub\nTryExec=streamhub-open\n" in hub.read_bytes()
    assert hub_icon.read_bytes() == (root/'share/streamhub.svg').read_bytes()
    assert "Exec=streamhub-open --youtube\n" in app.read_text()
    assert (prefix/'bin/streamhub-open').read_bytes() == (data.build/'streamhub-open').read_bytes()
    assert existing.read_bytes() == (data.build/'streamhub').read_bytes()
    assert command('install') == 'verified'
    assert command('install','--launchers-only') == 'verified'
    saved = app.read_bytes()
    app.write_bytes(b'edited')
    command('rollback',code,fail=True)
    assert app.read_bytes() == b'edited' and (prefix/'bin/streamhub-youtube').exists()
    app.write_bytes(saved)
    # The old process may still hold a replaced executable. Restore the
    # exact file before the check so only the active-player guard can fire.
    original_exe = home/'original-exe'
    existing.rename(original_exe)
    shutil.copy('/usr/bin/sleep', existing)
    with sp.Popen([existing, '20'], env=env) as process:
        try:
            original_exe.replace(existing)
            command('rollback',code,fail=True,reason='Close the running StreamHub player')
            assert app.read_bytes() == saved and process.poll() is None
        finally:
            process.terminate()

    # Execute only the archive reader locally. No PIN verifier, SSH, ARM
    # build, real home, remote service or GUI is involved.
    helper = runpy.run_path(str(root/'bin/tv-provider-apps'))
    archive = helper['payload'](None)
    with tarfile.open(fileobj=io.BytesIO(archive), mode='r:gz') as stage:
        assert sorted(stage.getnames()) == ['SHA256SUMS', 'provider-apps']
    restore = helper['remote_command'](lambda command: command, archive, 'rollback', code)
    local = shlex.split(restore)
    assert len(local) == 8 and local[:7] == ['timeout','-k','4','70','python3','-IB','-c']
    sp.run(local, input=archive, cwd=home, env=env, timeout=8, check=True)
    assert existing.read_bytes() == b'previous' and not app.exists()
    assert not hub.exists() and not hub_icon.exists()
    command('rollback',code)
    assert existing.read_bytes() == b'previous' and existing.stat().st_mode & 0o777 == 0o711
    assert not app.exists() and not (prefix/'bin/streamhub-youtube').exists()
    assert not (prefix/'bin/streamhub-open').exists()
    assert unrelated.read_bytes() == b'unrelated desktop'
    app.write_bytes(saved)
    app.chmod(0o644)
    command('rollback',code,fail=True,reason='no longer active')
    assert app.read_bytes() == saved
    app.unlink()
    app.symlink_to(unrelated)
    command('install',fail=True)
    assert existing.read_bytes() == b'previous' and unrelated.read_bytes() == b'unrelated desktop'
    app.unlink()
    # Update the old package's exact Hub command only. Both content and
    # permissions are restored, including on the normal rollback path.
    new = (root/'share/streamhub.desktop').read_bytes()
    old = new.replace(b"Exec=streamhub-open --hub\nTryExec=streamhub-open\n", b"Exec=streamhub %f\n")
    for content, mode, replace in ((old, 0o644, True), (old, 0o600, False),
                                   (old+b"Hidden=true\n", 0o644, False)):
        hub.write_bytes(content)
        hub.chmod(mode)
        ticket = command('install')
        assert hub.read_bytes() == (new if replace else content)
        assert command('install') == 'verified'
        command('rollback', ticket)
        assert hub.read_bytes() == content and hub.stat().st_mode & 0o777 == mode
        assert not app.exists() and existing.read_bytes() == b'previous'
        hub.unlink()
    print("PASS exact Hub shortcut upgrade, rollback, local edits and permissions")
    (package/'bin/streamhub-wpe').write_bytes(b'changed')
    command('install',fail=True)
    assert existing.read_bytes() == b'previous' and not app.exists()
    print("PASS install, repeat, shared binaries, concurrent edits, active player, build-free rollback, tamper checks")
    catalog = sp.check_output([data.build/'streamhub-wpe','--list-providers'],env=env,text=True)
    sites = [line.split('\t') for line in catalog.splitlines()]
    for flags in (['--also','netflix','--also','prime'], ['--all-providers']):
        package = home/flags[0]
        extra = ['--gst-packages', data.gst_packages] if data.gst_packages else []
        sp.run([root/'bin/provider-apps', 'stage','--build',data.build,'--out',package,*flags,*extra],
               env=env, check=True)
        entries = sorted((package/'share/applications').glob('*.desktop'))
        sp.run(['desktop-file-validate',*entries],env=env,check=True)
        assert len(entries) == (len(sites) + 2 if flags[0]=='--all-providers' else 5)
        manifest = package/'manifest.json'
        original = manifest.read_bytes()
        tampered = json.loads(original)
        tampered['files']['../unexpected'] = {}
        manifest.write_text(json.dumps(tampered))
        command('install',fail=True)
        assert not app.exists()
        manifest.write_bytes(original)
        sp.run(['sha256sum','--quiet','-c','SHA256SUMS'],cwd=package,env=env,check=True)
        if extra:
            plugins = prefix/'lib/streamhub/gstreamer-1.0'
            plugins.parent.mkdir(parents=True, exist_ok=True)
            if plugins.exists():
                plugins.rmdir()
            plugins.symlink_to(home)
            command('install',fail=True,reason='linked StreamHub codec directory')
            assert plugins.is_symlink() and not app.exists()
            plugins.unlink()
            plugins.mkdir()
            leftover = plugins/'unknown.so'
            leftover.write_bytes(b'unrelated')
            command('install',fail=True,reason='Unexpected contents in the StreamHub codec directory')
            assert leftover.read_bytes() == b'unrelated' and not app.exists()
            leftover.unlink()
        code = command('install')
        assert code.startswith('update-')
        for provider, ident, title in sites:
            entry = prefix/'share/applications'/(ident+'.desktop')
            if flags[0]!='--all-providers' and provider not in ('iplayer','netflix','prime'):
                assert not entry.exists()
                continue
            config = configparser.ConfigParser()
            config.read(entry)
            item = config['Desktop Entry']
            assert item['Name']==title and item['StartupWMClass']==ident and item['Icon']==ident
            assert item['Exec'].split()==['streamhub-open','--provider',provider]
            assert item['TryExec'] == 'streamhub-open'
            assert ET.parse(prefix/'share/icons/hicolor/scalable/apps'/(ident+'.svg')).getroot().tag.endswith('svg')
        assert bool(list(prefix.glob('lib/streamhub/gstreamer-1.0/*.so'))) == bool(extra)
        assert (prefix/'lib/streamhub/gstreamer-1.0/libgstpulseaudio.so').is_file() == bool(extra)
        assert command('install')=='verified'
        if extra:
            leftover.write_bytes(b'added after install')
            command('install',fail=True,reason='Unexpected contents in the StreamHub codec directory')
        command('rollback',code)
        if extra:
            assert leftover.read_bytes() == b'added after install'
            leftover.unlink()
        assert not list(prefix.glob('lib/streamhub/gstreamer-1.0/*'))
        assert not list(prefix.glob('share/applications/org.omarchy.streamhub-*.desktop'))
        assert not hub.exists() and not hub_icon.exists()
        assert existing.read_bytes()==b'previous' and unrelated.read_bytes()==b'unrelated desktop'
    print("PASS optional launchers, catalog identities, extra path rejection and complete rollback")

    # Upgrade a mix of previously packaged, app-managed and hand-edited entries.
    custom = app.parent/'org.omarchy.streamhub-iplayer.desktop'
    extra = app.parent/'org.omarchy.streamhub-netflix.desktop'
    art = icons/(extra.stem+'-managed.svg')
    canonical = app.parent/'org.omarchy.streamhub-prime.desktop'
    canonical_icon = icons/(canonical.stem+'.svg')
    for path in (hub, hub_icon, custom, art):
        path.write_bytes(b'custom fixture')
    for path in (canonical, canonical_icon, app, extra):
        shutil.copyfile(package/path.relative_to(prefix), path)
    app.write_bytes(app.read_bytes()+b'X-StreamHub-Managed=true\nHidden=true\n')
    extra.write_text(extra.read_text().replace('Icon='+extra.stem, 'Icon='+art.stem)
                     + 'X-StreamHub-Managed=true\n')
    def user_assets():
        return [(p.stat().st_ino, p.stat().st_mode, p.read_bytes())
                for p in (hub, hub_icon, custom, app, extra, art, canonical, canonical_icon)]

    initial = user_assets()
    code = command('install')
    assert code.startswith('update-') and command('install') == 'verified'
    assert initial == user_assets()
    assert all(not (icons/(p.stem+'.svg')).exists() for p in (app, custom, extra))
    command('rollback',code)
    assert initial == user_assets() and existing.read_bytes() == b'previous'
    print("PASS upgrade and rollback preserve hub, hidden, managed, canonical and custom entries")
