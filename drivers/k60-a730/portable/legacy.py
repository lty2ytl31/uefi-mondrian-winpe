#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Package D7VK without a Windows system DLL or a vendor ICD."""
from hashlib import sha256
from pathlib import Path
from struct import unpack_from
import subprocess
import sys
import tarfile
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

here = Path(__file__).resolve().parents[1]
product = 'K60-D7VK-2.5.zip'
architectures = {'arm64':0xaa64, 'x86':0x14c}
names = ('ddraw.dll','vulkan-1.dll')
intro = """K60  |  D7VK 2.5  |  Windows PE 实验版

供 Direct3D 3、5、6、7 即时模式应用测试。纯二维 DirectDraw 仍由系统处理。
不支持 Direct3D 保留模式。部分旧程序使用序号导入，可能与 D7VK 不兼容。

按应用程序架构选择一个目录。普通 32 位 x86 游戏选 x86，原生 ARM64 程序选 arm64。
仅在应用副本中测试。将同一目录的 ddraw.dll 和 vulkan-1.dll 放到目标 EXE 旁。
已有同名 DLL 时不要覆盖，不要混用架构或复制到系统目录。移除新加的 DLL 即可撤回。
不需要替换其他 DXVK 文件。Direct3D 8 至 11 的 DXVK 组件另放在图形工具的 compat 中。

需要对应架构的系统 DirectDraw、可用的 Vulkan 驱动和 D7VK 所需设备特性。
加载器本身不能提供渲染。此包没有 Vulkan ICD、系统 DLL 或内核驱动。
在 K60 上尚未验证渲染、硬件加速或 x86 程序运行环境。上游不测试 Windows。

此版本修改自 WinterSnowfall/d7vk v2.5。使用系统绝对路径加载 DirectDraw，
只在应用和系统目录搜索 Vulkan 加载器，并修正 D3D6 和 D3D7 采样器的枚举边界。
上游许可与来源见 NOTICE.txt。
项目源码 https://github.com/lty2ytl31/adreno730-windows-arm64
"""


def crlf(text):
    return text.replace('\r\n','\n').replace('\n','\r\n').encode('utf-8-sig')


def notices(work):
    blocks = ['K60 Windows adaptation of D7VK 2.5. Modified library lookup and sampler state sentinel.',
              'Third-party sources retain their respective licenses.']
    lines = (here/'d7vk.lock').read_text().splitlines()
    lines += [l for l in (here/'runtime.lock').read_text().splitlines() if l.startswith('vk')]
    for line in lines:
        folder,digest,repo,rev = line.split()
        path = work/'dist'/(folder.replace('/','_')+'.tar.gz')
        if sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError('unexpected source archive '+folder)
        blocks.append(f'{folder}   https://github.com/{repo}/tree/{rev}')
        found = False
        with tarfile.open(path) as archive:
            for f in archive:
                item = f.name.partition('/')[2]
                if f.isfile() and (item.startswith(('LICENSE','COPYING','NOTICE'))
                                   or item == 'include/openvr/LICENSE'):
                    blocks.append('--- '+folder+'/'+item+' ---\n'+archive.extractfile(f).read().decode())
                    found = True
        if not found:
            raise ValueError('missing upstream notice for '+folder)
    blocks.append('--- LLVM-MinGW ---\n'+(work/'tools/mingw/LICENSE.TXT').read_text())
    return crlf('\n\n'.join(blocks))


def checksums(files):
    return ''.join(sha256(b).hexdigest()+'  '+n+'\n' for n,b in sorted(files.items())).encode()


def payload(work):
    files = {}
    for arch,machine in architectures.items():
        for name in names:
            key = arch+'/'+name
            data = (work/'artifacts/d7vk'/key).read_bytes()
            offset, = unpack_from('<I',data,60)
            if (data[:2] != b'MZ' or data[offset:offset+4] != b'PE\0\0'
                    or unpack_from('<H',data,offset+4)[0] != machine
                    or not unpack_from('<H',data,offset+22)[0]&0x2000):
                raise ValueError('wrong architecture or file type for '+key)
            files[key] = data
    files['README.txt'] = crlf(intro)
    files['NOTICE.txt'] = notices(work)
    files['SHA256SUMS.txt'] = checksums(files)
    return {'d7vk/'+k:v for k,v in files.items()}


def verify(work,path):
    expected = payload(work)
    with ZipFile(path) as z:
        if z.namelist()!=list(expected) or any(z.read(k)!=v for k,v in expected.items()):
            raise ValueError('unexpected D7VK payload')
    return expected


def build(work):
    subprocess.run([sys.executable,here/'tests/d7vk.py',work],check=True)
    dest = work/product
    tmp = dest.with_suffix('.zip.new')
    with ZipFile(tmp,'w') as z:
        for k,v in payload(work).items():
            info = ZipInfo(k,(2026,12,14,0,0,0))
            info.external_attr = 0o100644 << 16
            z.writestr(info,v,compress_type=ZIP_DEFLATED,compresslevel=9)
    verify(work,tmp)
    tmp.replace(dest)
    manifest = checksums({dest.name:dest.read_bytes()})
    dest.with_suffix('.zip.sha256').write_bytes(manifest)
    print(manifest.decode(),end='')


if __name__ == '__main__':
    build(Path(sys.argv[1]).resolve())
