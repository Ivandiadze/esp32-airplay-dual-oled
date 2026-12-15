"""Pack a blank-board image for ESP32-S3. Only for full-chip installations."""
from pathlib import Path
import sys, hashlib, struct, binascii
build, out = map(Path,sys.argv[1:3])
def checked(name, capacity):
    data=(build/name).read_bytes()
    if not (len(data)<=capacity and data[0]==0xe9 and data[12:14]==b'\x09\x00'
            and data[23]==1 and hashlib.sha256(data[:-32]).digest()==data[-32:]):
        raise ValueError(name)
    return data
boot=checked('bootloader/bootloader.bin',0x8000)
recovery=checked('recovery.bin',0x140000)
app=checked('squeezelite.bin',0x2a0000)
if not app[48:80].startswith(b'1.3.0-') or app!=(out/'airplay-1.3.0.bin').read_bytes():
    raise ValueError('Application version')
pt=(build/'partition_table/partition-table.bin').read_bytes()
entries={struct.unpack_from('<HBBII',pt,i) for i in range(0,len(pt)-31,32)}
for entry in [(1,0,0xd000,0x2000),(0,0,0x10000,0x140000),(0,16,0x150000,0x2a0000)]:
    if (0x50aa,*entry) not in entries: raise ValueError(entry)
# Match IDF otatool switch_ota_partition(0). Blank OTA data boots recovery.
seq=struct.pack('<I',1)
ota=seq+b'\xff'*24+struct.pack('<I',binascii.crc32(seq,0xffffffff))
image=bytearray(b'\xff'*(0x150000+len(app)))
for offset,part in [(0,boot),(0x8000,pt),(0xd000,ota),(0x10000,recovery),(0x150000,app)]:
    image[offset:offset+len(part)]=part
if image[0x9000:0xd000]!=b'\xff'*0x4000: raise ValueError('NVS must be erased')
factory=out/'airplay-1.3.0-factory.bin'
factory.write_bytes(image)
files=[factory,out/'airplay-1.3.0.bin']
sums=''.join(hashlib.sha256(f.read_bytes()).hexdigest()+'  '+f.name+'\n' for f in files)
(out/'SHA256SUMS.txt').write_text(sums)
print(sums)
