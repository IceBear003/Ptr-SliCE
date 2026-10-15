"""Independent byte-level golden output for the project-owned x86 ELF."""
MASK=(1<<64)-1

def initial(line,word):
    if line%4==0:return 0
    if line%4==1:return 0xfedcba9876543210^line
    if line%4==2:return 0x100000000+16*line+word
    x=(0x9e3779b97f4a7c15*(1+8*line+word))&MASK
    x=((x^(x>>30))*0xbf58476d1ce4e5b9)&MASK
    x=((x^(x>>27))*0x94d049bb133111eb)&MASK
    return x^(x>>31)

def golden():
    digest=14695981039346656037
    for line in range(128):
        image=bytearray().join(initial(line,w).to_bytes(8,'little') for w in range(8))
        for offset in (0,31,63):image[offset]=(17*line+13*offset+9)&255
        if line==0:
            image[24:32]=((int.from_bytes(image[24:32],'little')+1)&MASK).to_bytes(8,'little')
        for byte in image:digest=((digest^byte)*1099511628211)&MASK
    return f'PACT_CPU passed digest={digest:016x}\n'

def shared_golden():
    digest=14695981039346656037
    for line in range(128):
        if line%4==0:values=[0]*8
        elif line%4==1:values=[0x1234567800000000+line]*8
        elif line%4==2:values=[0x200000000+64*line+w for w in range(8)]
        else:values=[initial(line,w) for w in range(8)]
        image=bytearray().join(v.to_bytes(8,'little') for v in values)
        for offset in (0,31,63):image[offset]=(11*line+7*offset+3)&255
        for byte in image:digest=((digest^byte)*1099511628211)&MASK
    return f'PACT_SHARED passed rounds=128 atomic=256 digest={digest:016x}\n'
