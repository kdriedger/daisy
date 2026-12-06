import struct,sys
def rva2off(secs,r):
    for va,vs,rp,rs in secs:
        if va<=r<va+max(vs,rs): return r-va+rp
for p in sys.argv[1:]:
    b=open(p,'rb').read(); pe=struct.unpack_from('<I',b,0x3c)[0]; n=struct.unpack_from('<H',b,pe+6)[0]; opt=struct.unpack_from('<H',b,pe+20)[0]
    secs=[]; s=pe+24+opt
    for i in range(n): vs,va,rs,rp=struct.unpack_from('<IIII',b,s+40*i+8); secs.append((va,vs,rp,rs))
    magic=struct.unpack_from('<H',b,pe+24)[0]; imp=struct.unpack_from('<I',b,pe+24+(112 if magic==0x20b else 96)+8)[0]; o=rva2off(secs,imp); tot=0; out=[]
    while True:
        oft,_,_,nm,ft=struct.unpack_from('<IIIII',b,o); o+=20
        if not nm: break
        dll=b[rva2off(secs,nm):].split(b'\0')[0].decode(); t=rva2off(secs,oft or ft); c=0
        while struct.unpack_from('<I',b,t)[0]: c+=1; t+=4
        out.append(f'{dll}:{c}'); tot+=c
    print(p.split('/')[-1], tot, ' '.join(out))
