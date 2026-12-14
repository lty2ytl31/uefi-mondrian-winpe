#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Turn checked local builds into fixed, individually verifiable PE resources."""
from hashlib import sha256
from pathlib import Path
import struct
import sys
from zipfile import ZipFile
import zlib

inputs = (
    ('K60-A730-ARM64-development.zip', 'K60-A730-dev/',
     ('8fbd6e3abdc9e3c216a23e81460f5e66bc9fa38ce8603cdb666d3515fec98d76',
      '48a36e5eaeb241f216021bc9924ca14cd1684f9f4fdc37c677fb39abcc23e787')),
    ('bringup/K60-A730-first-submit-development.zip', 'K60-A730-first-submit-development/',
     ('b61a96a6d0a632dff17c07e1061f7a4ece6e679107ea49f64f6ff717e1b1dc0f',)))
# Paths never come from a runtime archive. Keep the DXVK shims away from the probe.
probe = ('k60-check.exe','vulkan_freedreno.dll')
graphics = probe + ('k60_turnip.json','vulkan-1.dll','k60_zink.dll','k60_d3d11umd.dll',
                    'k60_d3d12umd.dll','compat/d3d8.dll','compat/d3d9.dll',
                    'compat/d3d10core.dll','compat/d3d11.dll','compat/dxgi.dll',
                    'kernel/k60-a730.lib')
kernel = 'kernel/k60-first-submit.lib'


def utf8(text):
    return text.replace('\r\n','\n').replace('\n','\r\n').encode('utf-8-sig')


def files(work):
    import legacy
    out, notices = {}, []
    for i,(filename,top,digests) in enumerate(inputs):
        path = work/filename
        if sha256(path.read_bytes()).hexdigest() not in digests:
            raise ValueError('unexpected build: '+filename)
        with ZipFile(path) as z:
            rel = 'work/artifacts/' if i else 'artifacts/'
            checks = dict(line.split('  ',1)[::-1] for line in z.read(top+'SHA256SUMS').decode().splitlines())
            for name in ((kernel,) if i else graphics):
                data = z.read(top+rel+name)
                if checks[rel+name] != sha256(data).hexdigest():
                    raise ValueError('hash mismatch: '+name)
                if name.endswith(('.exe','.dll')):
                    off = int.from_bytes(data[60:64],'little')
                    if data[:2] != b'MZ' or data[off:off+6] != b'PE\0\0\x64\xaa':
                        raise ValueError('not Windows ARM64: '+name)
                if name.endswith('.lib') and not data.startswith(b'!<arch>\n'):
                    raise ValueError('not a library: '+name)
                out[name] = data
            for k in sorted(checks):
                if k.startswith('licenses/') or k in ('work/dist/sm8475/ArmSmmu4K/LICENSE','source/LICENSE'):
                    notices.append(f'--- {k} ---\n'+z.read(top+k).decode('utf-8',errors='replace'))
    # Remain outside the kernel installer's shared resource emitter.
    out.update(legacy.verify(work,work/legacy.product))
    notices.append('D7VK and Vulkan loader notices are in d7vk/NOTICE.txt.')
    notices.append((Path(__file__).resolve().parents[1]/'LICENSE').read_text())
    out['NOTICE.txt'] = utf8('\n\n'.join(notices))
    out['README.txt'] = utf8("""Redmi K60   |   Adreno 730   |   Windows ARM64 开发版

本包提供图形检测和组件导出。没有可安装的 SYS、驱动 INF 或签名。
不会安装驱动、修改注册表、刷写手机或启用硬件加速。

双击 k60-check.exe，查看设备问题码、系统 Direct3D、系统 OpenGL 和本地 Turnip 的枚举结果。
检测程序和 vulkan_freedreno.dll 必须在同一目录。检测仅查询设备，未验证实际渲染。
ACPI\\K60G0730 是此项目给 K60 GPU 分配的设备标识。

vulkan-1.dll、k60_turnip.json 和 vulkan_freedreno.dll 为 Vulkan 加载器与 Mesa Turnip 组件。
k60_zink.dll 为 Mesa Zink 的 OpenGL 组件。
k60_d3d11umd.dll 与 k60_d3d12umd.dll 为 Direct3D 用户态组件。
compat 目录包含独立的 DXVK 兼容库。请保留该目录，勿将其中的 DLL 复制到系统目录或检测程序旁边。
d7vk 目录提供 Direct3D 3、5、6、7 即时模式兼容层。先读 d7vk/README.txt。
按应用架构选 x86 或 arm64，勿混用。两种架构仍需匹配的 Vulkan 驱动。
kernel 目录包含 k60-first-submit.lib 和首版 k60-a730.lib，供开发人员分别链接。
首次命令提交只在模拟环境中验证过，实际设备仍需板级供电、地址隔离、可信认证及完整 WDDM 后端。
本包不含启动镜像、GPU 微码、PE 或微软开发工具包。

构建来源
https://github.com/lty2ytl31/adreno730-windows-arm64/tree/main/drivers/k60-a730
图形组件与基础内核库来自 K60-A730-ARM64-development.zip，提交 509fd98。
首次提交内核库来自 K60-A730-first-submit-development.zip，提交 fcc38ef。
自有代码按 GPL-2.0-only 发布。第三方许可见 NOTICE.txt 和 d7vk/NOTICE.txt。
文件校验值见 SHA256SUMS.txt。
""")
    out['SHA256SUMS.txt'] = ''.join(sha256(b).hexdigest()+'  '+n+'\n' for n,b in sorted(out.items())).encode()
    return out


def icon():
    # A small resolution-independent circuit motif, rasterized for the Windows icon directory.
    layers = []
    for n in (16,32,48,64):
        pixels = bytearray()
        for y in reversed(range(n)):
            for x in range(n):
                cols = [0,0,0,0]
                for i in range(4):
                    for j in range(4):
                        a = abs((x+(i+.5)/4)*32/n-16)
                        b = abs((y+(j+.5)/4)*32/n-16)
                        if max(0,a-9)**2 + max(0,b-9)**2 > 6**2:
                            continue
                        color = (179+int(y*45/n),88+int((n-y)*40/n),20,255)
                        if 6 < max(a,b) < 8 or (8 <= max(a,b) < 11 and
                                (min(a,b)<1 or 3 < min(a,b)<5)):
                            color = (255,255,255,255)
                        if max(a,b)<3.5:
                            color = (225,222,99,255)
                        for k,v in enumerate(color):
                            cols[k] += v
                pixels.extend(c//16 for c in cols)
        mask = bytes(((n+31)//32)*4*n)
        layers.append((n,struct.pack('<IiiHHIIiiII',40,n,n*2,1,32,0,len(pixels),0,0,0,0)+pixels+mask))
    header = struct.pack('<HHH',0,1,len(layers))
    offset = 6+16*len(layers)
    blob = b''
    for n,data in layers:
        header += struct.pack('<BBBBHHII',n,n,0,0,1,32,len(data),offset+len(blob))
        blob += data
    return header+blob


def generate(work, build):
    emit(files(work),build)


def emit(payload,build):
    rc, entries = [], []
    for resource,(name,data) in enumerate(payload.items(),101):
        filename = f'part{resource}.z'
        compressed = zlib.compress(data,9)
        (build/filename).write_bytes(compressed)
        rc.append(f'{resource} RCDATA "{filename}"')
        digest = ','.join(f'0x{x:02x}' for x in sha256(data).digest())
        win = name.replace('/','\\\\')
        entries.append(f'{{L"{win}",{resource},{len(compressed)},{len(data)},{{{digest}}}}},')
    (build/'payload.rc').write_text('\n'.join(rc)+'\n')
    (build/'payload.inc').write_text('\n'.join(entries)+'\n')
    (build/'app.ico').write_bytes(icon())
    print('Payload',len(entries),'files',sum(map(len,payload.values())),'unpacked bytes')


if __name__ == '__main__':
    generate(*(Path(a).resolve() for a in sys.argv[1:]))
