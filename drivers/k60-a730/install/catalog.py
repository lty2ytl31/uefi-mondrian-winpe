#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Local test PKCS#7 catalog for the K60 SYS and INF. No private key handling."""
from asn1crypto import core
from hashlib import sha256
from pathlib import Path
from datetime import datetime, timezone
import pefile
import sys
import uuid

MS = "1.3.6.1.4.1.311."
def oid(value):
    return core.ObjectIdentifier(value).dump()

def der(tag, *values):
    data = b"".join(values)
    n = len(data)
    length = n.to_bytes(max(1,(n.bit_length()+7)//8),"big")
    return bytes([tag]) + (bytes([0x80 | len(length)]) if n >= 128 else b"") + length + data

def seq(*items):
    return der(0x30,*items)

def octets(data):
    return core.OctetString(data).dump()

def attr(name,*values):
    return seq(oid(MS+name),der(0x31,*values))

def name_value(key,value):
    return seq(core.BMPString(key).dump(),core.Integer(0x10010001).dump(),
               octets((value+"\0").encode("utf-16le")))

def authenticode(data):
    """This linker emits contiguous raw sections and no overlay."""
    p = pefile.PE(data=data,fast_load=True)
    opt = p.OPTIONAL_HEADER
    crc = opt.get_field_absolute_offset('CheckSum')
    security = opt.DATA_DIRECTORY[4]
    off = security.get_file_offset()
    end = opt.SizeOfHeaders
    for sec in sorted(p.sections,key=lambda s:s.PointerToRawData):
        if sec.SizeOfRawData:
            if sec.PointerToRawData != end:
                raise ValueError("unexpected gap in SYS")
            end += sec.SizeOfRawData
    if not (crc+4 <= off < opt.SizeOfHeaders-8 and
            end == security.VirtualAddress and end+security.Size == len(data)):
        raise ValueError("unexpected signer directory or overlay")
    return sha256(data[:crc]+data[crc+4:off]+data[off+8:end]).digest()

SHA256 = seq(oid("2.16.840.1.101.3.4.2.1"),core.Null().dump())
def member(name,digest):
    # CAT_MEMBERINFO2 encodes PE as [0] and INF as [2]. Both are SHA-256.
    pe = name.endswith(".sys")
    kind = seq(oid(MS+"2.1.15"),bytes.fromhex("300a030205a0a004a2028000")) if pe else (
        seq(oid(MS+"2.1.25"),bytes.fromhex("a2028000")))
    attrs = sorted([
        attr("12.2.3",der(0x80 if pe else 0x82)),
        attr("12.2.1",name_value("File",name.lower())),
        attr("12.2.1",name_value("OSAttr","2:10.0")),
        attr("2.1.4",seq(kind,seq(SHA256,octets(digest))))])
    return seq(octets(digest),der(0x31,*attrs))

def create(src, stem="K60A730", hwid=r"acpi\k60g0730"):
    inf = (src/(stem+".inf")).read_bytes()
    syshash = authenticode((src/(stem+".sys")).read_bytes())
    names = {stem+".inf":sha256(inf).digest(),stem+".sys":syshash}
    if stem == "K60A730" and (src/"K60Board.sys").is_file():
        names["K60Board.sys"] = authenticode((src/"K60Board.sys").read_bytes())
    entries = [member(k,v) for k,v in sorted(names.items(),key=lambda kv:kv[1])]
    extensions = [seq(oid(MS+"12.2.1"),octets(name_value(k,v))) for k,v in
                  [("OS","_v100_ARM64_RS3"),("HWID1",hwid)]]
    ctl = seq(seq(oid(MS+"12.1.1")),octets(uuid.uuid4().bytes_le),
              core.UTCTime(datetime.now(timezone.utc)).dump(),
              seq(oid(MS+"12.1.3"),core.Null().dump()),seq(*entries),
              der(0xa0,seq(*extensions)))
    signed = seq(core.Integer(1).dump(),der(0x31,SHA256),
                 seq(oid(MS+"10.1"),der(0xa0,ctl)),der(0x31))
    return seq(oid("1.2.840.113549.1.7.2"),der(0xa0,signed))

if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(create(Path(sys.argv[1])))
