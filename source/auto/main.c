/* Menoli auto - maestro residente da frame gen do GTA VI.
 * Fica rodando: dispara o boot3 (espera o jogo abrir e aplica heap + 3o buffer na abertura) e,
 * quando o 3o buffer estiver registrado, dispara o MihawkGen (ligado ate o jogo fechar).
 * Um elf so: o boot3 e o MihawkGen vao embutidos aqui (.incbin) e sao enviados da memoria ao carregador local
 * (127.0.0.1:9021). Nada precisa ficar em /data/lpz/bin. */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <signal.h>
#include <ps5/kernel.h>
typedef struct { uint32_t app_id; uint64_t u1; uint32_t app_type; char title_id[10]; char u2[0x3c]; } app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);
int sceNotificationSend(int userId, bool isLogged, const char *payload);
static void notify(const char *msg) {
  char buf[512];
  snprintf(buf, sizeof buf, "{\"rawData\":{\"viewTemplateType\":\"InteractiveToastTemplateB\",\"channelType\":\"Downloads\",\"useCaseId\":\"IDC\",\"toastOverwriteType\":\"No\",\"isImmediate\":true,\"priority\":100,\"viewData\":{\"message\":{\"body\":\"%s\"}},\"platformViews\":{}},\"createdDateTime\":\"2026-01-01T00:00:00.000Z\",\"expirationDuration\":0,\"queueType\":\"NotificationQueue\",\"viewTemplateType\":\"InteractiveToastTemplateB\",\"localNotificationId\":\"lpzfg\"}", msg);
  sceNotificationSend(0xFE, true, buf);
}
static pid_t find_game(void) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}; size_t sz = 0; pid_t found = -1;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
  void *buf = malloc(sz); if (!buf || sysctl(mib, 4, buf, &sz, NULL, 0)) return -1;
  for (char *p = buf; p < (char *)buf + sz;) { struct kinfo_proc *ki = (struct kinfo_proc *)p; p += ki->ki_structsize;
    app_info_t ai; memset(&ai, 0, sizeof ai);
    if (!sceKernelGetAppInfo(ki->ki_pid, &ai) && !strcmp(ki->ki_comm, "eboot.bin") && strstr(ai.title_id, "38500")) { found = ki->ki_pid; break; } }
  free(buf); return found;
}
static intptr_t sym(pid_t pid, const char *lib, const char *name) {
  uint32_t h = 0; if (kernel_dynlib_handle(pid, lib, &h)) return 0; return kernel_dynlib_dlsym(pid, h, name);
}
#define BASE 0x400000
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
static FILE *g_log;
static void logf2(const char *msg) { if (g_log) { fprintf(g_log, "%s\n", msg); fflush(g_log); } }
/* os dois payloads embutidos (caminhos passados pelo build: -DBOOT3_ELF / -DMIHAWK_ELF) */
#define STR2(x) #x
#define STR(x) STR2(x)
#define EMBED(name, file) __asm__(".section .rodata\n.balign 16\n.global " #name "\n" #name ":\n.incbin \"" file "\"\n" \
  ".global " #name "_end\n" #name "_end:\n.previous\n"); extern const unsigned char name[], name##_end[];
EMBED(elf_boot3, STR(BOOT3_ELF))
EMBED(elf_mihawk, STR(MIHAWK_ELF))
/* manda um ELF (da memoria) para o carregador local (elfldr) */
static int launch(const unsigned char *p, const unsigned char *end) {
  int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) return -2;
  struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(9021); a.sin_addr.s_addr = htonl(0x7f000001);
  if (connect(s, (struct sockaddr *)&a, sizeof a)) { close(s); return -3; }
  int rc = 0;
  while (p < end) { size_t n = end - p > 65536 ? 65536 : (size_t)(end - p); ssize_t w = write(s, p, n); if (w <= 0) { rc = -4; break; } p += w; }
  close(s); return rc;
}
/* estado da rotina do 3o buffer (boot3): 2 = pronto, 3 = jogo em HDR (nada acrescentado; frame gen nao roda em HDR ainda) */
static uint32_t third_buffer_state(pid_t pid) {
  uint32_t st = 0; kernel_proc_copyout(pid, BASE + 0xE7C7F00, &st, 4); return st;
}
/* o desbloqueador (gtavi-unlockfps: FPS 30, resolucao, sombras, volumetricos, motion blur, correcoes) ja roda? */
static int unlocker_running(void) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}; size_t sz = 0; int found = 0;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return 0;
  void *buf = malloc(sz); if (!buf || sysctl(mib, 4, buf, &sz, NULL, 0)) { free(buf); return 0; }
  for (char *p = buf; p < (char *)buf + sz;) { struct kinfo_proc *ki = (struct kinfo_proc *)p; p += ki->ki_structsize;
    if (strstr(ki->ki_comm, "gtavi_fps") || strstr(ki->ki_comm, "unlockfps")) { found = 1; break; } }
  free(buf); return found;
}
#ifdef LPZ_HDR_DIAG
/* HDR diagnostic: decodes the registration log the boot3 logger keeps in the game (see boot3/mkcave_diag.py) */
#define DIAG_LOG_VA (BASE + 0xE7C6000)
#define DIAG_ENTRY 0x1a0
static void diag_dump_reg(pid_t pid, int ciclo, int hdr) {
  static uint8_t page[0x1000], last[0x1000];
  if (kernel_proc_copyout(pid, DIAG_LOG_VA, page, sizeof page)) return;
  if (!memcmp(page, last, sizeof page)) return;
  memcpy(last, page, sizeof page);
  FILE *o = fopen("/data/lpz/hdrdiag_reg.txt", "w"); if (!o) return;
  uint32_t n = *(uint32_t *)page;
  fprintf(o, "LPZ HDR diag - sceVideoOutRegisterBuffers2 calls (cycle %d, boot3 state hdr=%d)\n", ciclo, hdr);
  fprintf(o, "calls seen: %u\n", n);
  uint32_t ne = n < 8 ? n : 8;
  for (uint32_t i = 0; i < ne; i++) {
    const uint64_t *e = (const uint64_t *)(page + 0x40 + i * DIAG_ENTRY);
    fprintf(o, "\n[entry %u] call #%lu  return=%#lx (eboot+%#lx)\n", i, e[10], e[0], e[0] - BASE);
    fprintf(o, "  handle=%ld set=%ld start=%ld buffers=%#lx count=%ld attr=%#lx a7=%#lx a8=%#lx fmtbyte=%lu\n",
            (long)(int32_t)e[1], (long)(int32_t)e[2], (long)(int32_t)e[3], e[4], (long)(int32_t)e[5], e[6], e[7], e[8], e[9]);
    const uint32_t *a = (const uint32_t *)(page + 0x40 + i * DIAG_ENTRY + 0x60);
    fprintf(o, "  attr dwords:"); for (int q = 0; q < 16; q++) fprintf(o, " %08x", a[q]); fprintf(o, "\n");
    uint32_t c = (uint32_t)e[5]; if (c > 8) c = 8;
    const uint64_t *r = (const uint64_t *)(page + 0x40 + i * DIAG_ENTRY + 0xa0);
    for (uint32_t k = 0; k < c; k++) fprintf(o, "  rec %u: data=%#lx meta=%#lx r0=%#lx r1=%#lx\n", k, r[k * 4], r[k * 4 + 1], r[k * 4 + 2], r[k * 4 + 3]);
  }
  fclose(o);
}
#endif
#ifdef LPZ_HDR_TEST
/* HDR test in two steps, one game session each (state in /data/lpz/hdr_test.txt):
 * step 1 = only the 3rd display buffer (no frame gen), step 2 = frame gen. "<n>-start" is written when a step
 * begins and "<n>-ok" once the game has closed and this launcher is still alive, so a freeze shows up as a step
 * that started and never finished. */
#define HDR_TEST_FILE "/data/lpz/hdr_test.txt"
static void hdr_test_get(char *st, size_t n) {
  st[0] = 0; FILE *t = fopen(HDR_TEST_FILE, "r"); if (!t) return;
  if (!fgets(st, (int)n, t)) st[0] = 0; fclose(t); st[strcspn(st, "\r\n")] = 0;
}
static void hdr_test_set(const char *st) { FILE *t = fopen(HDR_TEST_FILE, "w"); if (t) { fprintf(t, "%s\n", st); fclose(t); } }
static int game_is_hdr(pid_t pid) { uint8_t b = 0; kernel_proc_copyout(pid, BASE + 0xE7BBA94, &b, 1); return b == 24; }
#endif
int main(void) {
  mkdir("/data/lpz", 0777);
  g_log = fopen("/data/lpz/auto.txt", "w");
  logf2("lpz framegen auto: residente");
  /* o que a frame gen precisa do GTA VI FPS Unlocker agora vem no proprio LPZ (boot3). Se ele estiver rodando junto,
   * ele pode destravar o FPS (o padrao dele e fps=60) e brigar com as mesmas correcoes: avisa. */
  if (unlocker_running()) { logf2("aviso: GTA VI FPS Unlocker rodando junto (nao e preciso)"); notify("LPZ Framegen: an FPS unlocker is also running. Remove it from autoload, LPZ doesn't need it"); }
  notify("LPZ Framegen is on. Start GTA VI to play at 60 FPS");
  for (int ciclo = 1; ; ciclo++) {
    char line[160];
    /* 1. sem jogo: dispara o boot3 (ele espera o jogo para sempre) */
    while (find_game() > 0) sleep(2);              /* (se ligou com o jogo aberto, espera ele fechar) */
    int r = launch(elf_boot3, elf_boot3_end);
    snprintf(line, sizeof line, "ciclo %d: boot3 disparado rc=%d", ciclo, r); logf2(line);
    if (r) { sleep(10); continue; }
    /* 2. espera o jogo abrir e o 3o buffer ser registrado */
    pid_t pid = -1;
    for (;;) { pid = find_game(); if (pid > 0) break; sleep(1); }
    int ok = 0;
    /* rede de seguranca: o boot3 congela o jogo (SIGSTOP) para aplicar as correcoes; se ele cair no meio, o jogo
     * ficaria parado para sempre. Nos primeiros 30 s, manda SIGCONT a cada segundo (sem efeito se ja esta rodando). */
    int hdr = 0;
#ifdef LPZ_HDR_TEST
    int hdr_hdr_step = 0;
#endif
    for (int t = 0; t < 600 && find_game() == pid; t++) {
      if (t >= 3 && t < 30) kill(pid, SIGCONT);
      uint32_t st = third_buffer_state(pid);
      if (st == 2) { ok = 1; break; }
      if (st == 3) { hdr = 1; break; }
      sleep(1);
    }
    snprintf(line, sizeof line, "ciclo %d: jogo pid=%d 3o buffer=%d hdr=%d", ciclo, pid, ok, hdr); logf2(line);
    if (hdr) {
#ifdef LPZ_HDR_DIAG
      /* the injector in its read-only HDR mode: probes the display buffers and scans the game's textures, then exits */
      notify("LPZ Framegen DIAG: HDR on - recording diagnostics, play normally for 3 minutes");
      sleep(8);
      if (find_game() == pid) {
        r = launch(elf_mihawk, elf_mihawk_end);
        snprintf(line, sizeof line, "ciclo %d: diagnostico HDR disparado rc=%d", ciclo, r); logf2(line);
      }
#else
      notify("LPZ Framegen: 60 FPS doesn't work with HDR yet. Turn off HDR in the PS5 settings");
#endif
    } else if (ok) {
      sleep(8);                                     /* deixa a abertura assentar */
#ifdef LPZ_HDR_TEST
      if (game_is_hdr(pid)) {
        char st[32]; hdr_test_get(st, sizeof st);
        int step = !strcmp(st, "1-start") ? 1 : 2;   /* step 1 passed already (2026-11-30): a lost or empty state file goes to step 2 */
        if (!strcmp(st, "1-start") || !strcmp(st, "2-start")) {
          snprintf(line, sizeof line, "ciclo %d: HDR test step %c did not finish last time", ciclo, st[0]); logf2(line);
          notify(st[0] == '1' ? "LPZ HDR test: step 1 did not finish last time. Running it again" : "LPZ HDR test: step 2 did not finish last time. Running it again");
          sleep(4);
        }
        hdr_hdr_step = step; hdr_test_set(step == 1 ? "1-start" : "2-start");
        snprintf(line, sizeof line, "ciclo %d: HDR test step %d", ciclo, step); logf2(line);
        if (step == 1) { notify("LPZ HDR test 1/2: 3rd buffer only, no frame gen. Play 1-2 minutes, then close the game"); goto wait_close; }
        notify("LPZ HDR test 2/2: frame gen ON in HDR. Drive 2-3 minutes, then close the game");
      }
#endif
      if (find_game() == pid) {
        r = launch(elf_mihawk, elf_mihawk_end);
        snprintf(line, sizeof line, "ciclo %d: frame gen disparada rc=%d", ciclo, r); logf2(line);
      }
    } else {
      notify("LPZ Framegen: couldn't start this time. Close GTA VI and open it again");
    }
    /* 3. espera o jogo fechar */
#ifdef LPZ_HDR_TEST
  wait_close:
#endif
#ifdef LPZ_HDR_DIAG
    while (find_game() == pid) { diag_dump_reg(pid, ciclo, hdr); usleep(500000); }   /* often: the game may re-register while closing */
#else
    while (find_game() == pid) sleep(2);
#endif
    snprintf(line, sizeof line, "ciclo %d: jogo fechou", ciclo); logf2(line);
#ifdef LPZ_HDR_TEST
    if (hdr_hdr_step) {
      hdr_test_set(hdr_hdr_step == 1 ? "1-ok" : "2-ok");
      sleep(3);
      notify(hdr_hdr_step == 1 ? "LPZ HDR test 1/2 finished OK. Start GTA VI again for step 2" : "LPZ HDR test 2/2 finished OK. Send /data/lpz to Claude");
      hdr_hdr_step = 0;
    }
#endif
    sleep(2);
  }
  return 0;
}
