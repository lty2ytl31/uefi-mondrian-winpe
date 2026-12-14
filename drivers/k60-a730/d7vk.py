#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Stage D7VK v2.5 in isolation from DXVK. Only build the DirectDraw frontend."""
from hashlib import sha256
from pathlib import Path
import os
import subprocess
import sys
import tarfile
import tempfile
from urllib.request import urlopen

here = Path(__file__).resolve().parent
lock = here/'d7vk.lock'
targets = {'arm64': ('aarch64', 'aarch64'), 'x86': ('i686', 'x86')}


def extract(work):
    dist = work/'dist'
    dist.mkdir(parents=True,exist_ok=True)
    # Changing this port or a pin invalidates the entire source and object tree.
    key = sha256(Path(__file__).read_bytes()+lock.read_bytes()).hexdigest()
    root = work/'build'/'d7vk'/key[:16]
    root.mkdir(parents=True,exist_ok=True)
    src = root/'d7vk'
    for line in lock.read_text().splitlines():
        name, digest, repo, rev = line.split()
        archive = dist/(name.replace('/','_')+'.tar.gz')
        if not archive.exists():
            with urlopen(f'https://codeload.github.com/{repo}/tar.gz/{rev}',timeout=120) as f:
                data = f.read()
            if sha256(data).hexdigest()!=digest:
                raise ValueError('upstream digest: '+name)
            archive.write_bytes(data)
        if sha256(archive.read_bytes()).hexdigest()!=digest:
            raise ValueError('cache digest: '+name)
    if src.exists():
        if (src/'.pin').read_text()!=key:
            raise ValueError('unexpected D7VK tree')
        return root
    with tempfile.TemporaryDirectory(dir=root) as temp:
        for line in lock.read_text().splitlines():
            name = line.split()[0]
            out = Path(temp)/name
            out.mkdir(parents=True,exist_ok=True)
            with tarfile.open(dist/(name.replace('/','_')+'.tar.gz')) as archive:
                for member in archive:
                    member.name = member.name.partition('/')[2]
                    if member.name:
                        archive.extract(member,out,filter='data')
        tree = Path(temp)/'d7vk'
        # D7VK v2.5 src/ddraw/ddraw_main.cpp:15-78 also supports Wine's
        # ddraw_.dll. BYDJ ships the real system library for both bitnesses.
        # Use an absolute Unicode path and refuse a self-reference.
        main = tree/'src/ddraw/ddraw_main.cpp'
        code = main.read_text()
        start = code.index('  HMODULE GetProxiedDDrawModule()')
        end = code.index('  HRESULT CreateDirectDrawEx(', start)
        main.write_text(code[:start]+r'''  // K60 Windows PE port. Keep the system DirectDraw implementation intact.
  extern "C" IMAGE_DOS_HEADER __ImageBase;
  HMODULE GetProxiedDDrawModule() {
    static HMODULE module = []() -> HMODULE {
      wchar_t path[MAX_PATH];
      constexpr wchar_t leaf[] = L"\\ddraw.dll";
      const UINT n = ::GetSystemDirectoryW(path, MAX_PATH);
      if (!n || n > MAX_PATH - sizeof(leaf) / sizeof(*leaf))
        return nullptr;
      memcpy(path + n, leaf, sizeof(leaf));
      HMODULE system = ::LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
      if (system && system == reinterpret_cast<HMODULE>(&__ImageBase)) {
        ::FreeLibrary(system);
        return nullptr;
      }
      return system;
    }();
    return module;
  }

'''+code[end:])
        # src/vulkan/vulkan_loader.cpp:12-36. This is a Windows build.
        loader = tree/'src/vulkan/vulkan_loader.cpp'
        code = loader.read_text()
        before = 'HMODULE library = LoadLibraryA(dllName);'
        if code.count(before)!=1 or code.count('"winevulkan.dll",')!=1:
            raise ValueError('unexpected Vulkan loader')
        loader.write_text(code.replace('      "winevulkan.dll",\n','').replace(before,
            'HMODULE library = LoadLibraryExA(dllName, nullptr,\n'
            '        LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);'))
        # v2.5 ddraw_util.h:482-495 uses -1u outside the sampler enum.
        # Keep texture-stage fallthrough defined under Clang optimization.
        util = tree/'src/ddraw/ddraw_util.h'
        invalid = 'd3d9::D3DSAMPLERSTATETYPE(-1u)'
        sentinel = 'd3d9::D3DSAMP_FORCE_DWORD'
        code = util.read_text()
        if code.count(invalid)!=1:
            raise ValueError('unexpected sampler conversion')
        util.write_text(code.replace(invalid, sentinel+' /* K60: no sampler mapping */'))
        for gen in ('d3d6','d3d7'):
            device = tree/'src/ddraw'/gen/(gen+'_device.cpp')
            code = device.read_text()
            if code.count('stateType != -1u')!=2:
                raise ValueError('unexpected sampler dispatch')
            device.write_text(code.replace('stateType != -1u',
                                           'stateType != '+sentinel+' /* K60 */'))
        (tree/'.pin').write_text(key)
        tree.rename(src)
    return root


def build(work, root, arch):
    triplet, family = targets[arch]
    prefix = triplet+'-w64-mingw32-'
    env = os.environ.copy()
    env['PATH'] = str(work/'tools/mingw/bin')+os.pathsep+env['PATH']
    env['GIT_CEILING_DIRECTORIES'] = str(root)
    cross = root/(arch+'.ini')
    cross.write_text(f"""[binaries]
c = '{prefix}clang'
cpp = '{prefix}clang++'
ar = 'llvm-ar'
strip = 'llvm-strip'
windres = '{prefix}windres'
[properties]
needs_exe_wrapper = true
[host_machine]
system = 'windows'
cpu_family = '{family}'
cpu = '{family}'
endian = 'little'
[built-in options]
cpp_link_args = ['-static', '-Wl,--no-insert-timestamp']
""")
    def run(*args):
        subprocess.run(args,cwd=root,check=True,env=env)
    # package-release.sh:77-92, src/ddraw/meson.build:48-68. D3D9 is
    # statically linked into D7VK. Never replace the separate DXVK d3d9.dll.
    obj = root/arch
    if not (obj/'build.ninja').is_file():
        run('meson','setup',arch,'d7vk','--cross-file',cross,'--wrap-mode=nodownload',
            '-Dbuildtype=release','-Doptimization=2','-Db_ndebug=if-release',
            '-Denable_ddraw=true','-Denable_d3d9=true','-Denable_dxgi=false',
            '-Denable_d3d8=false','-Denable_d3d10=false','-Denable_d3d11=false')
    run('ninja','-C',arch,'-j',env.get('JOBS','4'),'src/ddraw/ddraw.dll')
    out = work/'artifacts/d7vk'/arch
    out.mkdir(parents=True,exist_ok=True)
    dll = out/'ddraw.dll'
    tmp = out/'ddraw.dll.new'
    run('llvm-strip','--strip-all','-o',tmp,obj/'src/ddraw/ddraw.dll')
    tmp.replace(dll)
    print(arch,sha256(dll.read_bytes()).hexdigest(),dll,flush=True)


if __name__=='__main__':
    if not 2<=len(sys.argv)<=3 or (len(sys.argv)==3 and sys.argv[2] not in targets):
        sys.exit('usage: python3 d7vk.py WORK [arm64|x86]')
    work = Path(sys.argv[1]).resolve()
    root = extract(work)
    for arch in (sys.argv[2:] or targets):
        build(work,root,arch)
