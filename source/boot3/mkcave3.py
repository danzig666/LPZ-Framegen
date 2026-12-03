"""LPZ boot3 - rotina que substitui a chamada do jogo a sceVideoOutRegisterBuffers2 (0x851e0d5): 3o buffer de tela.
Na 1a vez: se o jogo esta em HDR (byte de formato 24 em 0xE7BBA94, o mesmo que o jogo le logo antes do registro),
NAO acrescenta nada (estado 3) - o jogo fica como sem o LPZ (em HDR a frame gen nao funciona ainda, e o 3o buffer
junto dos buffers de 10 bits travou o console ao fechar o jogo). Em SDR: aloca e mapeia um buffer 4K (32 MiB), poe
na tabela do jogo logo apos os dele e registra count+1. Depois segue para o stub original.
Estado (CAVE_STATE): +0 estado (2 = pronto, 3 = HDR: nada feito), +4 indice do 3o, +8 va, +0x10 phys, +0x18 rc alloc,
+0x1c rc map, +0x20 count original. Monta com o clang (sintaxe Intel); enderecos absolutos (eboot em 0x400000)."""
import os, subprocess, tempfile
B = 0x400000
CAVE = B + 0x8f6bc00
STATE = B + 0xE7C7F00
FMT = B + 0xE7BBA94            # formato dos buffers de tela do jogo: 28 SDR (8 bits), 24 HDR (10 bits)
REG2, ALLOC, MAP, DMSIZE = B + 0x8f678e0, B + 0x8f669f0, B + 0x8f66a10, B + 0x8f66a00
HOOK = B + 0x851e0d5
HDR_TEST = os.environ.get('LPZ_CAVE_HDR', '0') == '1'   # teste HDR: acrescenta o 3o buffer tambem em HDR (gera cave_hdr.h)
HDR1 = """movabs rcx, {FMT}
movzx ecx, byte ptr [rcx]
cmp ecx, 24
jne sdr
mov dword ptr [rax], 3
jmp done
sdr:
"""
HDR2 = """movabs rcx, {FMT}
movzx ecx, byte ptr [rcx]
cmp ecx, 24
je done
"""
src = f"""
.intel_syntax noprefix
push rbp
mov rbp, rsp
push rdi
push rsi
push rdx
push rcx
push r8
push r9
sub rsp, 0x20
movabs rax, {STATE:#x}
cmp dword ptr [rax], 2
je again
cmp dword ptr [rax], 0
jne done
mov dword ptr [rax + 0x20], r8d
{'' if HDR_TEST else HDR1.format(FMT=hex(FMT))}mov dword ptr [rax], 1
movabs rax, {DMSIZE:#x}
call rax
xor edi, edi
mov rsi, rax
mov edx, 0x2000000
mov ecx, 0x200000
mov r8d, 11
lea r9, [rsp]
movabs rax, {ALLOC:#x}
call rax
movabs rdx, {STATE:#x}
mov dword ptr [rdx + 0x18], eax
test eax, eax
js done
mov qword ptr [rsp + 8], 0
lea rdi, [rsp + 8]
mov esi, 0x2000000
mov edx, 0x33
xor ecx, ecx
mov r8, qword ptr [rsp]
mov r9d, 0x200000
movabs rax, {MAP:#x}
call rax
movabs rdx, {STATE:#x}
mov dword ptr [rdx + 0x1c], eax
test eax, eax
js done
mov rax, qword ptr [rsp + 8]
mov qword ptr [rdx + 8], rax
mov rcx, qword ptr [rsp]
mov qword ptr [rdx + 0x10], rcx
mov rcx, qword ptr [rbp - 0x20]
mov r8d, dword ptr [rbp - 0x28]
mov dword ptr [rdx + 4], r8d
shl r8, 5
add rcx, r8
mov qword ptr [rcx], rax
mov qword ptr [rcx + 8], 0
mov qword ptr [rcx + 0x10], 0
mov qword ptr [rcx + 0x18], 0
inc dword ptr [rbp - 0x28]
mov dword ptr [rdx], 2
jmp done
again:
inc dword ptr [rax + 0x24]
{'' if HDR_TEST else HDR2.format(FMT=hex(FMT))}cmp dword ptr [rbp - 0x18], 0
jne done
mov r8d, dword ptr [rbp - 0x28]
cmp r8d, dword ptr [rax + 0x20]
jne done
cmp r8d, dword ptr [rax + 4]
jne done
mov rcx, qword ptr [rbp - 0x20]
shl r8, 5
add rcx, r8
mov rdx, qword ptr [rax + 8]
mov qword ptr [rcx], rdx
mov qword ptr [rcx + 8], 0
mov qword ptr [rcx + 0x10], 0
mov qword ptr [rcx + 0x18], 0
inc dword ptr [rbp - 0x28]
inc dword ptr [rax + 0x28]
done:
add rsp, 0x20
pop r9
pop r8
pop rcx
pop rdx
pop rsi
pop rdi
pop rbp
"""
llvm = r'C:/Program Files/LLVM/bin/'
tmp = tempfile.mkdtemp()
s, o, b = (os.path.join(tmp, x) for x in ('c.s', 'c.o', 'c.bin'))
open(s, 'w').write(src)
subprocess.check_call([llvm + 'clang.exe', '-target', 'x86_64-unknown-none', '-c', s, '-o', o])
subprocess.check_call([llvm + 'llvm-objcopy.exe', '-O', 'binary', '--only-section=.text', o, b])
code = open(b, 'rb').read()
code += b'\xe9' + ((REG2 - (CAVE + len(code) + 5)) & 0xffffffff).to_bytes(4, 'little')   # jmp REG2
hook = b'\xe8' + ((CAVE - (HOOK + 5)) & 0xffffffff).to_bytes(4, 'little')                 # call CAVE
assert len(code) <= 0x400, len(code)                                                     # espaco livre ate o fim da pagina
old = open('cave_3buf.h').read()
assert ('CAVE_CALL[5] = {%s}' % ','.join(str(x) for x in hook)) in old, 'chamada diferente da versao anterior'
with open('cave_hdr.h' if HDR_TEST else 'cave.h', 'w', newline='\n') as f:
    f.write('#define CAVE_ADDR %#xULL\n#define CAVE_STATE %#xULL\n#define CAVE_HOOK %#xULL\n' % (CAVE, STATE, HOOK))
    f.write('static const uint8_t CAVE_CODE[%d] = {%s};\n' % (len(code), ','.join(str(x) for x in code)))
    f.write('static const uint8_t CAVE_CALL[5] = {%s};\nstatic const uint8_t CAVE_ORIG[5] = {0xe8, 0x06, 0x98, 0xa4, 0x00};\n' % ','.join(str(x) for x in hook))
print(len(code), 'bytes; chamada', hook.hex())
