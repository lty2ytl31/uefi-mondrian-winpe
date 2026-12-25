#!/usr/bin/env python3
"""Strict release allowlist. Inspect ignored files too. Run from a source-only tree."""
from pathlib import Path
import argparse, ast, hashlib, os, re, stat, subprocess, sys
from collections import Counter

root = Path(__file__).resolve().parents[1]
os.chdir(root)
cli = argparse.ArgumentParser(description=__doc__)
cli.add_argument("--tree", choices=["files", "index", "HEAD"], default="files")
mode = cli.parse_args().tree
issues = []
files = {}
types = Counter()
keywords = Counter()
large = 1024 * 1024
allowed = set("c h inc s inf dec dsc fdf asl aslc sh py txt md patch sha256 tsv".split())
names = {"LICENSE", "Makefile", ".gitignore", ".gitattributes", "SHA256SUMS"}
forbidden = set("build binaries out tmp temp logs cache tables __pycache__ .ssh .gnupg .git .env keys secrets .venv node_modules".split())
blocked = re.compile(r"(?i)(?:^|\.)(?:sys|exe|dll|cat|pdb|lib|obj|o|a|elf|so|efi|wim|iso|esd|bin|img|simg|raw|vhdx?|fd|fv|dtb|aml|tlv|mbn|zip|rar|tar|gz|cab|7z|pem|pfx|p12|pvk|key|cer|spc|crt|p7b|p7s|csr|der|auth|jks|keystore|kdbx)(?:\.|$)")
magic = (b"MZ",b"\x7fELF",b"PK\x03\x04",b"PK\x05\x06",b"MSWIM",b"ANDROID!",b"AVB0",
         b"\x1f\x8b",b"\xfd7zXZ",b"7z\xbc\xaf",b"Rar!",b"MSCF",b"\x89PNG",b"\xff\xd8\xff",
         b"\xd0\r\xfe\xed",b"\x3a\xff\x26\xed",b"\xf1\x30\x9f\xb5",b"\xd4\xc3\xb2\xa1",
         b"\x30\x82",b"\x30\x81",b"\x30\x83",b"\x30\x84",b"openssh-key-v1\0")
patterns = {
 'private material': r'-----BEGIN [A-Z0-9 ]*(?:KEY|CERTIFICATE|PKCS|X509|PGP|CMS)|PuTTY-User-Key-File-[0-9]+:|ssh-(?:rsa|ed25519)\s+AAAA',
 'credentials': r'(?i)\b(?:password|passwd|client[_-]?secret|access[_-]?token|api[_-]?key|auth[_-]?token|token|secret|private[_-]?key)\b[\s"\x27]*[:=]\s*["\x27]?[a-z0-9/+=_.:-]{8,}|\bBearer\s+[a-z0-9_.+/=-]{10,}|(?:https?|ssh)://[^\s/]+@',
 'token': r'(?:gh[pousr]_[\w]{20,}|github_pat_[\w]{30,}|(?:AKIA|ASIA)[A-Z0-9]{16}|sk-[A-Za-z0-9_-]{20,}|xox[baprs]-[\w-]{15,}|eyJ[\w-]{10,}\.[\w-]{10,}\.[\w-]{10,}|AIza[\w-]{30,}|glpat-[\w-]{16,})',
 'email': r'(?i)[a-z0-9._%+-]+@[a-z0-9.-]+\.[a-z]{2,}',
 'host path': r'(?i)/(?:home|users|root|media|mnt|tmp|run/user|var/home)/[^\s]+|[a-z]:[\\/]+(?:users|documents and settings)[\\/]+',
 'encoded data': r'[A-Za-z0-9+/]{128,}|\bMII[A-Za-z0-9+/]{45,}|(?:0x[0-9a-fA-F]{1,2}\s*,\s*){32}|(?:\\x[0-9a-fA-F]{2}){24}|(?:^[ \t]*[A-Za-z0-9+/]{48,}={0,2}[ \t]*\r?\n){3,}|^GIT binary patch',
}
patterns = {k:re.compile(v,re.M) for k,v in patterns.items()}
def git(*args):
    return subprocess.check_output(["git",*args])
def check(path):
    rel = path.as_posix()
    fn = path.name
    if path.is_symlink() or not stat.S_ISREG(path.lstat().st_mode) or path.stat().st_nlink != 1:
        issues.append((rel,"link or non-regular")); return
    ext = path.suffix[1:].lower()
    if fn not in names and (ext not in allowed or blocked.search(fn) or fn.startswith(".") or fn.lower() in {"shellcode.h","secureboot-keys.inc"}):
        issues.append((rel,"filename"))
    types[ext if fn not in names else fn] += 1
    buf = path.read_bytes()
    if len(buf)>large: issues.append((rel,"size"))
    if buf.startswith(magic) or buf[40:44]==b"_FVH" or buf[32769:32774]==b"CD001":
        issues.append((rel,"magic"))
    if re.search(rb'[\0-\x08\x0b\x0e-\x1f\x7f]',buf): issues.append((rel,"binary control"))
    try: text=buf.decode("utf-8-sig")
    except UnicodeError: issues.append((rel,"encoding")); return
    for name,rx in patterns.items():
        for hit in rx.finditer(rel+"\n"+text):
            # Literal simulator addresses and display selector, reviewed in source.
            line_no=text.count("\n",0,max(0,hit.start()-len(rel)-1))
            if name == "credentials" and (rel,text.splitlines()[line_no].strip()) in {
                ("research/wifi-stage2-1-research/dma.py", "tlb={};size=0x199000;tok" "en=0x199100;poll=[]"),
                ("scripts/test-winpe-ddr16.py", "tok" "en = BUF+0x20000"),
                ("scripts/test-winpe-ddr16.py", "tok" "en='msm_drm.dsi_display0=qcom,mdss_dsi_m11a_42_02_0a_dsc_cmd:'"),
            }:
                print("reviewed non-secret", rel, line_no+1)
                continue
            issues.append((rel,name,text.count("\n",0,max(0, hit.start()-len(rel)-1))+1))
    for word in ("token","password","credential","private key","secret","bearer"):
        keywords[word]+=len(re.findall(r"\b"+word+r"\b", text, re.I))
    if ext=="py": ast.parse(text, filename=rel)
    if ext=="sh": subprocess.run(["bash","-n",rel],check=True)
    files[rel] = (len(buf),hashlib.sha1(b"blob "+str(len(buf)).encode()+b"\0"+buf).hexdigest(),
                  "100755" if path.stat().st_mode & 0o100 else "100644")
def walk(dirpath):
    for f in dirpath.iterdir():
        if f == Path(".git") and f.is_dir() and not f.is_symlink(): continue
        if not f.is_symlink() and f.is_dir():
            if f.name.lower() in forbidden: issues.append((str(f),"forbidden dir"))
            walk(f)
        else: check(f)
walk(Path("."))
if mode!="files":
    if git("rev-parse","--show-toplevel").decode().strip()!=str(root):
        sys.exit("Unexpected repository")
    items = git("ls-files","--stage","-z") if mode=="index" else git("ls-tree","-rz","HEAD")
    found = set()
    for entry in items.split(b"\0")[:-1]:
        meta,rel = entry.decode().split("\t",1)
        perm,a,b=meta.split()
        oid=a if mode=="index" else b
        if (mode=="index" and b!="0") or (mode=="HEAD" and a!="blob") or rel not in files or files[rel][1:]!=(oid,perm):
            issues.append((rel,"tree mismatch"))
        found.add(rel)
    for rel in files.keys()-found: issues.append((rel,"not tracked"))
print("tree",mode,"files",len(files),"bytes",sum(v[0] for v in files.values()),"largest",max((v[0],k) for k,v in files.items()))
print("types",dict(sorted(types.items())))
print("review keywords (not evidence of credentials)",dict(keywords))
for issue in issues[:40]:print("REVIEW",*issue)
print("violations",len(issues))
sys.exit(bool(issues))
