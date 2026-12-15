from pathlib import Path
import struct, subprocess, sys, io
from PIL import Image, ImageDraw

root=Path(__file__).resolve().parents[1]
build=root/'build'; build.mkdir(exist_ok=True)
out=root/'out';out.mkdir(parents=True,exist_ok=True)
run=lambda cmd:subprocess.run(cmd,cwd=build,check=True)
# Build the native desktop program with the Windows x64 calling convention.
# The available GNU linker accepts ELF input and emits PE; import libraries
# are ordinary Win32 import thunks. No generated DLL is distributed.
flags=['-std=c11','-Os','-Wall','-Wextra','-Werror','-Wno-missing-field-initializers',
       '-DAPP_WINDOWS','-U_FORTIFY_SOURCE','-D_FORTIFY_SOURCE=0','-mabi=ms','-mno-red-zone','-maccumulate-outgoing-args',
       '-fshort-wchar','-fpie','-fvisibility=hidden','-fno-stack-protector',
       '-fno-asynchronous-unwind-tables','-fno-unwind-tables','-ffreestanding',
       '-fno-ident','-fstack-clash-protection','-fcf-protection=none','-fno-tree-loop-distribute-patterns']
objs=[]
for name in ['erp.c','snmp.c','collect.c','plat_win.c','ui_data.c']:
    path=root/'native'/name;obj=path.stem+'.o';run(['gcc',*flags,'-c',str(path),'-o',obj]);objs.append(obj)
dlls={
 'kernel32':'''GetModuleFileNameW ExitProcess GetLastError GetTickCount64 GetLocalTime Sleep CreateMutexW ReleaseMutex CloseHandle GetFileAttributesW CreateDirectoryW MoveFileExW DeleteFileW CreateFileW ReadFile WriteFile FlushFileBuffers GetFileSizeEx SetFilePointerEx CreatePipe SetHandleInformation PeekNamedPipe CreateProcessW WaitForSingleObject GetExitCodeProcess TerminateProcess CreateThread MultiByteToWideChar WideCharToMultiByte GetEnvironmentVariableW GetSystemTimeAsFileTime FileTimeToSystemTime SystemTimeToTzSpecificLocalTime FindFirstFileW FindNextFileW FindClose GetCommandLineW GetCurrentProcessId''',
 'shell32':'''ShellExecuteExW''',
 'user32':'''MessageBoxW''',
 'ws2_32':'''WSAStartup socket bind listen accept recv send closesocket setsockopt getsockname htons ntohs sendto recvfrom WSAIoctl WSAGetLastError connect ioctlsocket select''',
 'bcrypt':'''BCryptGenRandom''',
 'advapi32':'''CredWriteW CredReadW CredDeleteW CredFree''',
 'msvcrt':'''malloc calloc realloc free memset memmove memcpy memcmp memchr strlen strcmp strncmp strchr atoi _vsnprintf'''}
symbols=sorted(set(' '.join(dlls.values()).split()))
(build/'import_stubs.s').write_text('.text\n'+''.join('.globl '+sym+'\n'+sym+':\n' for sym in symbols)+'ret\n')
run(['as','import_stubs.s','-o','import_stubs.o']);libs=[]
for name, syms in dlls.items():
    (build/(name+'.def')).write_text(f'LIBRARY {name.upper()}.dll\nEXPORTS\n'+'\n'.join(syms.split())+'\n')
    lib='lib'+name+'.a';run(['ld','-m','i386pep','--shared','--entry','0','--out-implib',lib,'-o',name+'.dll',name+'.def','import_stubs.o']);libs.append(lib)

def printer_icon(size):
    im=Image.new('RGBA',(256,256))
    g=ImageDraw.Draw(im)
    g.rounded_rectangle((8,8,248,248),radius=56,fill='#0b6e7e')
    for (x,y,c) in [(56,56,'#1aa7d9'),(136,56,'#d4308c'),(56,136,'#f2b705'),(136,136,'#ffffff')]:
        g.rounded_rectangle((x,y,x+64,y+64),radius=16,fill=c)
    buf=io.BytesIO();im.resize((size,size),Image.Resampling.LANCZOS).save(buf,format='PNG');return buf.getvalue()
sizes=[16,32,48,256];icons=[printer_icon(s) for s in sizes]
group=struct.pack('<HHH',0,1,len(sizes))+b''.join(struct.pack('<BBBBHHIH',s%256,s%256,0,0,1,32,len(b),i+1) for i,(s,b) in enumerate(zip(sizes,icons)))
manifest=b'''<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0"><assemblyIdentity version="1.0.0.0" processorArchitecture="amd64" name="EpsonResetterPro.App" type="win32"/><description>Epson Resetter Pro</description><trustInfo xmlns="urn:schemas-microsoft-com:asm.v3"><security><requestedPrivileges><requestedExecutionLevel level="asInvoker" uiAccess="false"/></requestedPrivileges></security></trustInfo><compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1"><application><supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/></application></compatibility></assembly>'''
tree={3:{i+1:{1033:b} for i,b in enumerate(icons)},14:{1:{1033:group}},24:{1:{1033:manifest}}}
rs=bytearray();patches=[]
def align():rs.extend(b'\0'*(-len(rs)%4))
def gen(node):
    align();offset=len(rs)
    if isinstance(node,bytes):
        rs.extend(b'\0'*16);pos=len(rs);rs.extend(node);struct.pack_into('<IIII',rs,offset,pos,len(node),0,0);patches.append(offset);return offset
    rs.extend(struct.pack('<IIHHHH',0,0,0,0,0,len(node)));table=len(rs);rs.extend(b'\0'*(8*len(node)))
    for i,(ident,child) in enumerate(sorted(node.items())):
        sub=gen(child);struct.pack_into('<II',rs,table+i*8,ident,sub|(0x80000000 if isinstance(child,dict) else 0))
    return offset
gen(tree);align();(build/'resources.bin').write_bytes(rs)
(build/'resources.s').write_text('.section .rsrc,"a"\n.incbin "resources.bin"\n.section .data\n.balign 8\n.quad app_start\n')
run(['as','resources.s','-o','resources.o'])
exe=out/'EpsonResetterPro.exe'
run(['ld','-m','i386pep','--subsystem','windows:6.0','--entry','app_start','--image-base','0x140000000','--stack','1048576,65536',
     '--dynamicbase','--enable-reloc-section','--nxcompat','--high-entropy-va','--no-insert-timestamp',
     '-Map','app.map','--strip-all','-o',str(exe),*objs,'resources.o',*libs])
pe=bytearray(exe.read_bytes());off=struct.unpack_from('<I',pe,0x3c)[0];n=struct.unpack_from('<H',pe,off+6)[0];opt=struct.unpack_from('<H',pe,off+20)[0];sections=off+24+opt
for si in range(n):
    s=sections+40*si
    if pe[s:s+8].rstrip(b'\0')==b'.rsrc':
        va,_,raw=struct.unpack_from('<III',pe,s+12)
        for p in patches:struct.pack_into('<I',pe,raw+p,va+struct.unpack_from('<I',pe,raw+p)[0])
        break
else:raise ValueError('resource directory missing')
# Refresh the optional PE checksum after fixing the section-relative resource RVAs.
checkoff=off+24+64;struct.pack_into('<I',pe,checkoff,0)
acc=0
for (word,) in struct.iter_unpack('<H',pe):acc+=word;acc=(acc&0xffff)+(acc>>16)
acc=(acc&0xffff)+(acc>>16);struct.pack_into('<I',pe,checkoff,acc+len(pe))
exe.write_bytes(pe);print(exe,len(pe))
