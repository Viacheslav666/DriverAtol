#!/usr/bin/env python3
"""Replace the Android ARM64 native library of a 1C add-in layout (MANIFEST.XML bundle zip) with the ATOL JNI-frame
proxy (v3/v5, which embeds the original). Everything else (entries, order, names, timestamps, attrs, STORED method) is kept.
Usage: repack.py <layout.bin> <proxy.so> <out.bin>
Refuses unless the layout's ARM64 lib is byte-identical to the original embedded in the proxy."""
import sys, zipfile, hashlib, xml.etree.ElementTree as ET

src, proxy_path, out = sys.argv[1:4]
proxy = open(proxy_path, 'rb').read()
zin = zipfile.ZipFile(src)
names = [i.filename for i in zin.infolist()]
man_name = next(n for n in names if n.upper() == 'MANIFEST.XML')
root = ET.fromstring(zin.read(man_name))
ns = '{http://v8.1c.ru/8.2/addin/bundle}'
print('bundle name:', root.get('name'))
target = None
for c in root.iter(ns + 'component'):
    print('  ', c.attrib)
    if c.get('os') == 'Android' and c.get('arch') == 'ARM64' and c.get('codeType', 'c++') == 'c++':
        target = c.get('path')
if not target or target not in names:
    sys.exit('no Android ARM64 c++ entry found in manifest')
orig = zin.read(target)
print('ARM64 entry:', target, len(orig), hashlib.sha256(orig).hexdigest())
pos = proxy.find(orig[:4096])
if pos < 0 or proxy[pos:pos + len(orig)] != orig:
    sys.exit('REFUSED: proxy does not embed this exact original (wrong layout or wrong proxy build)')
print('proxy embeds this original at file offset', hex(pos))

zout = zipfile.ZipFile(out, 'w')
for i in zin.infolist():
    data = proxy if i.filename == target else zin.read(i.filename)
    ni = zipfile.ZipInfo(i.filename, i.date_time)
    ni.compress_type = i.compress_type
    ni.create_system = i.create_system
    ni.create_version = i.create_version
    ni.extract_version = i.extract_version
    ni.external_attr = i.external_attr
    ni.internal_attr = i.internal_attr
    ni.flag_bits = i.flag_bits
    ni.extra = i.extra
    ni.comment = i.comment
    zout.writestr(ni, data)
zout.comment = zin.comment
zout.close()

# verify
a, b = zipfile.ZipFile(src), zipfile.ZipFile(out)
assert [x.filename for x in a.infolist()] == [x.filename for x in b.infolist()]
for x, y in zip(a.infolist(), b.infolist()):
    assert x.compress_type == y.compress_type and x.date_time == y.date_time and x.external_attr == y.external_attr
    if x.filename == target:
        assert b.read(y.filename) == proxy
    else:
        assert a.read(x.filename) == b.read(y.filename), x.filename
assert b.testzip() is None
d = open(out, 'rb').read()
print('OK ->', out, len(d), 'bytes')
print('sha256', hashlib.sha256(d).hexdigest())
print('md5   ', hashlib.md5(d).hexdigest(), '(1C layout digest)')
