/* Menoli boot3 - na abertura: 3o buffer de tela (intercepta o registro dos buffers do jogo,
 * acrescentando um nosso no mesmo conjunto) + reduz o heap de render ("transient") do GTA VI na abertura, para sobrar
 * memoria direta livre (para a frame gen). Nao altera arquivos: so a memoria do processo.
 *
 * Fluxo: rodar com o jogo FECHADO -> espera o GTA VI abrir (ate 10 min) -> congela o processo
 * (SIGSTOP) -> confere os bytes originais e que o heap ainda nao foi criado -> troca
 * 0x2d80 paginas (728 MB) por HEAP_PAGES -> descongela. Log em /data/lpz/boot3.txt
 * Baseado nos enderecos publicados pelo ps5-fpsunlocker-gta6 (base_highres). */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <time.h>
#include <ps5/kernel.h>
#ifdef FOUR_BUF
#include "cave4.h"   /* versao Private: 3o e 4o buffer (quadro extra quando o jogo atrasa) */
#elif defined(LPZ_HDR_ON)
#include "cave_hdr.h"   /* HDR test: the 3rd buffer is added in HDR too (mkcave3.py with LPZ_CAVE_HDR=1) */
#else
#include "cave.h"
#endif
typedef struct { uint32_t app_id; uint64_t u1; uint32_t app_type; char title_id[10]; char u2[0x3c]; } app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);
int sceNotificationSend(int userId, bool isLogged, const char *payload);
static void notify(const char *msg) {
  char buf[512];
  snprintf(buf, sizeof buf, "{\"rawData\":{\"viewTemplateType\":\"InteractiveToastTemplateB\",\"channelType\":\"Downloads\",\"useCaseId\":\"IDC\",\"toastOverwriteType\":\"No\",\"isImmediate\":true,\"priority\":100,\"viewData\":{\"message\":{\"body\":\"%s\"}},\"platformViews\":{}},\"createdDateTime\":\"2026-01-01T00:00:00.000Z\",\"expirationDuration\":0,\"queueType\":\"NotificationQueue\",\"viewTemplateType\":\"InteractiveToastTemplateB\",\"localNotificationId\":\"lpzfg\"}", msg);
  sceNotificationSend(0xFE, true, buf);
}
#define BASE            0x400000UL
#define HEAP_IMM        (BASE + 0x3e0fb70)   /* b8 50350000 (Pro) bb 802d0000 (base) */
#define HEAP_CREATED    (BASE + 0xe3d1f20)   /* qword: paginas do heap, 0 ate ser criado */
#define HEAP_PAGES_STOCK 0x2d80u             /* 728 MB em paginas de 64 KB */
#ifdef FOUR_BUF
#define POOL_CUT         0xA000000ULL        /* 160 MB: 2 buffers de tela (64) + MihawkGen (94) */
#else
#define POOL_CUT         0x8000000ULL        /* 128 MB tirados do pool principal */
#endif
static const uint8_t STOCK[10] = {0xb8, 0x50, 0x35, 0x00, 0x00, 0xbb, 0x80, 0x2d, 0x00, 0x00};

static FILE *g_log;
static long ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }

static pid_t find_game(void) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}; size_t sz = 0; pid_t found = -1;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
  sz += 16 * 1024;
  void *buf = malloc(sz); if (!buf) return -1;
  if (sysctl(mib, 4, buf, &sz, NULL, 0)) { free(buf); return -1; }
  for (char *p = buf; p < (char *)buf + sz;) { struct kinfo_proc *ki = (struct kinfo_proc *)p; if (ki->ki_structsize <= 0) break; p += ki->ki_structsize;
    if (strcmp(ki->ki_comm, "eboot.bin")) continue;
    app_info_t ai; memset(&ai, 0, sizeof ai);
    if (!sceKernelGetAppInfo(ki->ki_pid, &ai) && strstr(ai.title_id, "38500")) { found = ki->ki_pid; break; } }
  free(buf); return found;
}
static int write_code(pid_t pid, intptr_t addr, const void *buf, size_t len) {
  if (!kernel_proc_copyin(pid, buf, addr, len)) return 0;
  intptr_t pg = addr & ~0x3fffL; size_t n = ((addr + len + 0x3fff) & ~0x3fffL) - pg;
  int old = kernel_get_vmem_protection(pid, pg, n);
  if (kernel_mprotect(pid, pg, n, PROT_READ | PROT_WRITE | PROT_EXEC)) return -1;
  int rc = kernel_proc_copyin(pid, buf, addr, len);
  kernel_mprotect(pid, pg, n, old);
  return rc;
}
#ifdef LPZ_HDR_DIAG
/* HDR diagnostic: logger on the sceVideoOutRegisterBuffers2 import stub (mkcave_diag.py). Only writes if the stub
 * still jumps through the expected GOT slot, the logger area is empty code padding and the log page is all zero. */
#include "cave_diag.h"
static void diag_install(pid_t pid) {
  uint8_t st[6]; kernel_proc_copyout(pid, DIAG_STUB, st, 6);
  if (memcmp(st, DIAG_STUB_ORIG, 6)) {
    fprintf(g_log, "diag: stub do registro diferente: %02x%02x%02x%02x%02x%02x - logger nao instalado\n", st[0], st[1], st[2], st[3], st[4], st[5]);
    return;
  }
  uint8_t area[sizeof DIAG_CODE]; kernel_proc_copyout(pid, DIAG_LOGGER, area, sizeof area);
  for (size_t i = 0; i < sizeof area; i++) if (area[i] != 0 && area[i] != 0xcc) {
    fprintf(g_log, "diag: area do logger ocupada (byte %zu = %02x) - logger nao instalado\n", i, area[i]); return;
  }
  static uint8_t page[0x1000]; kernel_proc_copyout(pid, DIAG_LOG, page, sizeof page);
  int nz = 0; for (size_t i = 0; i < sizeof page; i++) nz += page[i] != 0;
  if (nz) { fprintf(g_log, "diag: pagina do log em uso (%d bytes nao zero) - logger nao instalado\n", nz); return; }
  int r1 = write_code(pid, DIAG_LOGGER, DIAG_CODE, sizeof DIAG_CODE);
  uint8_t c1[sizeof DIAG_CODE]; kernel_proc_copyout(pid, DIAG_LOGGER, c1, sizeof c1);
  if (r1 || memcmp(c1, DIAG_CODE, sizeof c1)) { fprintf(g_log, "diag: falha ao escrever o logger rc=%d\n", r1); return; }
  int r2 = write_code(pid, DIAG_STUB, DIAG_STUB_NEW, 6);
  kernel_proc_copyout(pid, DIAG_STUB, st, 6);
  fprintf(g_log, "diag: logger do registro instalado rc=%d confere=%d (log em %#llx)\n", r2, !memcmp(st, DIAG_STUB_NEW, 6), DIAG_LOG);
}
#endif
/* com o processo congelado: 1 = aplicado, 0 = ainda nao carregado (tentar de novo), <0 = desistir */
static int try_patch(pid_t pid) {
  uint8_t cur[10]; uint64_t created = 0;
  if (kernel_proc_copyout(pid, HEAP_IMM, cur, sizeof cur)) return 0;      /* eboot ainda nao mapeado */
  if (cur[0] == 0 && cur[5] == 0) return 0;
  if (memcmp(cur, STOCK, 10)) {
    fprintf(g_log, "bytes do heap diferentes: "); for (int i = 0; i < 10; i++) fprintf(g_log, "%02x", cur[i]);
    fprintf(g_log, "\n"); return -1;
  }
  if (kernel_proc_copyout(pid, HEAP_CREATED, &created, 8)) return 0;
  if (created) { fprintf(g_log, "tarde demais: heap ja criado (%lu paginas)\n", created); return -2; }
  /* memoria para a frame gen: tirada do POOL PRINCIPAL do jogo (streaming, 6236 MB), como o
   * unlocker faz no base_highres; o heap de render fica no tamanho original (resolucao maior). */
  static const uint32_t POOL_RVAS[10] = {0xc7a3e1u, 0xc7a627u, 0x148f3b7u, 0x64a230eu, 0x67a2cf2u,
                                         0x8480de4u, 0x84811d7u, 0x85443a4u, 0x8b032ecu, 0x8b03968u};
  const uint64_t POOL_STOCK = 0x185c00000ULL, POOL_NEW = POOL_STOCK - POOL_CUT;
  for (int i = 0; i < 10; i++) {
    uint64_t v = 0; kernel_proc_copyout(pid, BASE + POOL_RVAS[i], &v, 8);
    if (v != POOL_STOCK) { fprintf(g_log, "pool: local %d diferente (%#lx)\n", i, v); return -7; }
  }
  int rc = 0;
  for (int i = 0; i < 10 && !rc; i++) {
    rc = write_code(pid, BASE + POOL_RVAS[i], &POOL_NEW, 8);
    uint64_t v = 0; kernel_proc_copyout(pid, BASE + POOL_RVAS[i], &v, 8);
    if (v != POOL_NEW) rc = -1;
  }
  fprintf(g_log, "pool principal: %lu -> %lu MB rc=%d (heap de render original, %u MB)\n",
          POOL_STOCK >> 20, POOL_NEW >> 20, rc, HEAP_PAGES_STOCK / 16);
  if (rc != 0) return -3;
  /* rotina do 3o buffer + troca da chamada do registro */
  uint8_t h[5]; kernel_proc_copyout(pid, CAVE_HOOK, h, 5);
  if (memcmp(h, CAVE_ORIG, 5)) { fprintf(g_log, "chamada do registro diferente: %02x%02x%02x%02x%02x\n", h[0], h[1], h[2], h[3], h[4]); return -5; }
  static const uint8_t zero[0x30];   /* estado da rotina: ate +0x28 (contadores de registros extras) */
  kernel_proc_copyin(pid, zero, CAVE_STATE, sizeof zero);
  int r1 = write_code(pid, CAVE_ADDR, CAVE_CODE, sizeof CAVE_CODE);
  int r2 = write_code(pid, CAVE_HOOK, CAVE_CALL, 5);
  uint8_t c1[16], c2[5]; kernel_proc_copyout(pid, CAVE_ADDR, c1, 16); kernel_proc_copyout(pid, CAVE_HOOK, c2, 5);
  int ok = !memcmp(c1, CAVE_CODE, 16) && !memcmp(c2, CAVE_CALL, 5);
  fprintf(g_log, "3o buffer: rotina rc=%d gancho rc=%d confere=%d\n", r1, r2, ok);
#ifdef LPZ_HDR_DIAG
  if (ok) diag_install(pid);
#endif
  return ok ? 1 : -6;
}
/* Alteracoes no jogo (PPSA38500 01.002.001; locais publicados pelo gtavi-unlockfps), v1.2: so
 *  close_fix   - CE-108255-1 ao fechar o jogo: pula a checagem sincrona SAVEDATAA00/SPACECHECK00.dat
 *  motion blur - desligado (a frame gen precisa)
 *  resolucao   - interna ate 60% (a frame gen precisa; sobrescreve a de outro payload na mesma forma)
 * O resto (graficos, clima) fica com o jogo ou com outro payload. Cada trecho so e escrito se estiver com os
 * bytes originais (ou ja na forma conhecida); bytes desconhecidos: nao mexe. */
struct fix_site { uint32_t rva; uint8_t len; uint8_t orig[20], patch[20]; };
static const struct fix_site CLOSE_FIX[] = {
  {0x65742c0u, 7, {0x48,0x8d,0x9d,0x54,0xfe,0xff,0xff}, {0x31,0xdb,0xe9,0x49,0x04,0x00,0x00}},   /* lea rbx,[rbp-0x1ac] -> xor ebx,ebx; jmp */
};
/* graficos para a frame gen (enderecos do GTA VI 01.002.001; so aplica se o original bater):
 *   motion blur desligado (o borrao estraga o quadro gerado), sombras e volumetricos mais leves (folga de GPU
 *   para a frame gen manter os 30 FPS do jogo). Achados publicados pelo GTA VI FPS Unlocker (leomars32012-cyber). */
static const struct fix_site MB_FIX[] = {
  {0x4067792u, 6, {0x8a,0x80,0x28,0x05,0x00,0x00}, {0x30,0xc0,0x90,0x90,0x90,0x90}},   /* motion blur: mov al,[rax+0x528] -> xor al,al */
  {0x64bbf36u, 6, {0x8a,0x80,0x28,0x05,0x00,0x00}, {0x30,0xc0,0x90,0x90,0x90,0x90}},   /* motion blur (2o) */
};
/* resolucao interna: TAA2U::Update() vira "escala fixa" (18 bytes): mov eax,<escala>; mov [rdi+0x90],eax;
 * mov [rdi+0x94],eax; ret. A frame gen foi feita para 60% (2304x1296 numa saida 4K). */
static struct fix_site g_res_fix = {0x62eadc0u, 18,
  {0xc4,0xe2,0x79,0x18,0x05,0x23,0x0c,0x99,0x03,0xc5,0xf8,0x13,0x87,0x90,0x00,0x00,0x00,0xc3}, {0}};
static int read_res_pct(void) {   /* "res_pct=" no config do LPZ (menu: Render resolution); padrao 60 */
  int v = 60; FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "res_pct=", 8)) v = atoi(l + 8); fclose(c); }
  return v >= 50 && v <= 60 ? v : 60;   /* 50 a 60%: acima disso a frame gen nao cabe (configs antigas com 65/67 viram 60) */
}
static void build_res_fix(int pct) {
  float f = pct / 100.0f; uint32_t b; memcpy(&b, &f, 4);
  static const uint8_t tail[13] = {0x89,0x87,0x90,0x00,0x00,0x00, 0x89,0x87,0x94,0x00,0x00,0x00, 0xc3};
  g_res_fix.patch[0] = 0xb8; memcpy(g_res_fix.patch + 1, &b, 4); memcpy(g_res_fix.patch + 5, tail, 13);
}
/* resolucao interna: se o trecho esta original, aplica. Se outro payload (ex.: o unlocker) ja trocou a funcao pela
 * mesma forma com outra escala, sobrescreve a escala com a do LPZ. Bytes desconhecidos: nao arrisca. */
static void enforce_res(pid_t pid, int pct) {
  uint8_t cur[18]; const struct fix_site *r = &g_res_fix;
  if (kernel_proc_copyout(pid, BASE + r->rva, cur, 18)) { fprintf(g_log, "resolucao: leitura falhou\n"); return; }
  if (!memcmp(cur, r->patch, 18)) { fprintf(g_log, "resolucao: ja estava em %d%%\n", pct); return; }
  int ours_shape = cur[0] == 0xb8 && !memcmp(cur + 5, r->patch + 5, 13);
  if (memcmp(cur, r->orig, 18) && !ours_shape) { fprintf(g_log, "resolucao: bytes desconhecidos (outro payload?), nao aplicada\n"); notify("LPZ Framegen: another mod changed the game's resolution. Turn off its resolution option"); return; }
  if (ours_shape) { float v; memcpy(&v, cur + 1, 4); fprintf(g_log, "resolucao: outro payload deixou %.0f%%, sobrescrevendo\n", v * 100.0f); }
  int rc = write_code(pid, BASE + r->rva, r->patch, 18);
  if (!rc && (kernel_proc_copyout(pid, BASE + r->rva, cur, 18) || memcmp(cur, r->patch, 18))) rc = -1;
  fprintf(g_log, "resolucao interna (TAA2U): aplicada rc=%d\n", rc);
}
static void apply_fix_group(pid_t pid, const struct fix_site *s, int n, const char *name) {
  int orig = 1, done = 1; uint8_t cur[sizeof s->orig];   /* mesmo tamanho dos bytes guardados (antes 10: o de 18 estourava) */
  for (int i = 0; i < n; i++) {
    if (s[i].len > sizeof cur) { fprintf(g_log, "%s: tamanho invalido\n", name); return; }
    if (kernel_proc_copyout(pid, BASE + s[i].rva, cur, s[i].len)) { fprintf(g_log, "%s: leitura falhou\n", name); return; }
    if (memcmp(cur, s[i].orig, s[i].len)) orig = 0;
    if (memcmp(cur, s[i].patch, s[i].len)) done = 0;
  }
  if (done) { fprintf(g_log, "%s: ja estava aplicada\n", name); return; }
  if (!orig) { fprintf(g_log, "%s: bytes diferentes do esperado, nao aplicada\n", name); return; }
  int rc = 0;
  for (int i = 0; i < n && !rc; i++) {
    rc = write_code(pid, BASE + s[i].rva, s[i].patch, s[i].len);
    if (!rc && (kernel_proc_copyout(pid, BASE + s[i].rva, cur, s[i].len) || memcmp(cur, s[i].patch, s[i].len))) rc = -1;
  }
  fprintf(g_log, "%s: aplicada rc=%d\n", name, rc);
}
int main(void) {
  mkdir("/data/lpz", 0777);
  g_log = fopen("/data/lpz/boot3.txt", "w"); if (!g_log) return 1;
  setvbuf(g_log, NULL, _IONBF, 0);
  fprintf(g_log, "lpz framegen boot3: esperando o GTA VI abrir\n");
  if (find_game() > 0) { fprintf(g_log, "o jogo ja esta aberto: feche e rode de novo\n"); fclose(g_log); notify("LPZ Framegen: GTA VI was already open. Close it and open it again"); return 1; }
#ifndef WAIT_FOREVER
  notify("LPZ Framegen: ready. Start GTA VI");
#endif
  long start = ms_now(); pid_t pid = -1;
#ifdef WAIT_FOREVER
  for (;;) { pid = find_game(); if (pid > 0) break; usleep(2000); }   /* modo automatico: espera o jogo para sempre */
#else
  while (ms_now() - start < 600000) { pid = find_game(); if (pid > 0) break; usleep(1000); }
#endif
  if (pid <= 0) { fprintf(g_log, "o jogo nao abriu em 10 min\n"); fclose(g_log); notify("LPZ Framegen: GTA VI wasn't opened in time. Load LPZ again"); return 1; }
  fprintf(g_log, "pid=%d achado em %ld ms\n", pid, ms_now() - start);
  int r = 0, tries = 0;
  for (; tries < 5000; tries++) {                       /* ate ~5 s de tentativas */
    int frozen = !kill(pid, SIGSTOP);
    r = try_patch(pid);
    if (frozen) kill(pid, SIGCONT);
    if (r != 0) break;
    usleep(1000);
  }
  fprintf(g_log, "resultado=%d tentativas=%d\n", r, tries);
  if (r != 0) { int frozen = !kill(pid, SIGSTOP);         /* correcoes do jogo (do desbloqueador) */
    /* v1.2: o LPZ so mexe no que a frame gen precisa (motion blur desligado, resolucao interna ate 60%) e na correcao
     * de fechar o jogo. Graficos, clima etc. ficam com o jogo ou com outro payload. */
    apply_fix_group(pid, CLOSE_FIX, 1, "close_fix (fechar o jogo)");
    apply_fix_group(pid, MB_FIX, 2, "motion blur (a frame gen precisa)");
    int pct = read_res_pct(); build_res_fix(pct);
    fprintf(g_log, "resolucao interna: %d%%\n", pct);
    enforce_res(pid, pct);
    if (frozen) kill(pid, SIGCONT); }
  fclose(g_log);
  notify(r == 1 ? "LPZ Framegen: getting 60 FPS ready..." : "LPZ Framegen: couldn't prepare the game. Close GTA VI and open it again");
  return r == 1 ? 0 : 1;
}
