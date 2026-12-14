#!/usr/bin/env python3
"""Check WPE bundle discovery without starting WebKit or loading plugins."""
from pathlib import Path
import runpy
import shlex
import subprocess as sp
import tempfile

if not __debug__:
    raise SystemExit("Python assertions must be enabled")

root = Path(__file__).resolve().parents[1]
installer = runpy.run_path(str(root/'bin/provider-apps'))
source = r'''
#include "codec_path.h"
#include <cstdio>
int main() {
    web::useLocalCodecs();
    const char *keys[] = {"GST_PLUGIN_PATH", "GST_PLUGIN_PATH_1_0", "GST_REGISTRY", "GST_REGISTRY_1_0"};
    for (auto key : keys) {
        if (auto value = g_getenv(key)) std::printf("%s=%s\n", key, value);
    }
}
'''

with tempfile.TemporaryDirectory() as d:
    home = Path(d)
    prefix = home/'prefix'
    cache = home/'cache'
    binary = prefix/'bin/probe'
    binary.parent.mkdir(parents=True)
    env = dict(PATH='/usr/bin:/bin', HOME=d, TMPDIR=d, XDG_CACHE_HOME=str(cache), LC_ALL='C.UTF-8')

    def run(*cmd, **overrides):
        return sp.check_output(cmd, cwd=home, env={**env, **overrides}, timeout=5, text=True).strip()

    flags = shlex.split(run('pkg-config', '--cflags', '--libs', 'gstreamer-1.0'))
    sp.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-DSTREAMHUB_GST_BUNDLE',
            '-I', root/'wpe', '-x', 'c++', '-', '-o', binary, *flags],
           cwd=home, env=env, timeout=30, text=True, input=source, check=True)
    plugins = prefix/installer['PLUGIN_DIR']
    check = installer['check_plugin_directory']
    assert not run(binary)
    plugins.mkdir(parents=True)
    for file in installer['CODECS']:
        (prefix/file).touch()
    version = plugins/'VERSION'
    version.write_text('0.0.0\n')
    assert not run(binary)
    version.write_text(run('pkg-config', '--modversion', 'gstreamer-1.0') + '\n')
    check(prefix)
    enabled = dict(GST_PLUGIN_PATH=str(plugins), GST_PLUGIN_PATH_1_0=str(plugins),
                   GST_REGISTRY_1_0=str(cache/'streamhub/wpe/gst-registry.bin'))
    assert dict(line.split('=', 1) for line in run(binary).splitlines()) == enabled
    for key in (*enabled, 'GST_REGISTRY'):
        assert run(binary, **{key:'caller'}) == key + '=caller'
    blocked = home/'plain-file'
    blocked.touch()
    assert not run(binary, XDG_CACHE_HOME=str(blocked))

    def rejected():
        assert not run(binary)
        try:
            check(prefix)
        except RuntimeError:
            return
        raise AssertionError('installer accepted an unexpected plugin tree')

    extra = plugins/'unknown.so'
    extra.touch()
    rejected()
    check(prefix, rollback=True)  # only owned paths are removed
    extra.unlink()
    plugin = plugins/'libgstlibav.so'
    plugin.unlink()
    assert not run(binary)
    plugin.symlink_to(blocked)
    rejected()
    plugin.unlink()
    plugin.touch()
    for directory in (plugins, plugins.parent):
        saved = home/'saved'
        directory.rename(saved)
        directory.symlink_to(saved)
        rejected()
        directory.unlink()
        saved.rename(directory)
    assert dict(line.split('=', 1) for line in run(binary).splitlines()) == enabled
    print('PASS codec list, version, overrides, isolated registry, blocked cache, missing/unknown/linked plugins')
