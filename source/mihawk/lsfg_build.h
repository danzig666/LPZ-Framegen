/* LPZ Framegen - modo Lossless (LSFG): monta codigo, tabelas de descritores e listas de comandos
 * a partir das sequencias geradas pelo fg/lsfg/mklsfg.py (shaders do Lossless.dll do jogador).
 * Tres escalas de fluxo (50/65/75% de 4K). Incluido em main.c depois de tdesc/sh/barrier/upload. */
#pragma once
#ifdef NO_LSFG
/* versao de distribuicao: so o MihawkGen (nenhum shader do Lossless.dll no programa). Os outros tipos ficam vazios,
 * e o menu/config nunca os escolhem. */
#include "../lsfg/lsfg_types.h"
static const struct lp_pipe LP50, LP65, LP75, LQ50, LPCAP, VGP, LH50, LG50;
#else
#include "../lsfg/lsfg_pipe_lp50.h"
#include "../lsfg/lsfg_pipe_lp65.h"
#include "../lsfg/lsfg_pipe_lp75.h"
#include "../lsfg/lsfg_pipe_lq50.h"
#include "../lsfg/lsfg_pipe_lpcap.h"
#include "../lsfg/lsfg_pipe_vg.h"
#include "../lsfg/lsfg_pipe_lh50.h"
#include "../lsfg/lsfg_pipe_lg50.h"
#endif
#ifdef LPZ_HDR_TEST
#include "../lsfg/lsfg_pipe_mg_rec.h"   /* HDR test: recording also has the previous and current frame at full resolution */
#else
#include "../lsfg/lsfg_pipe_mg.h"
#endif
/* tipos: 1..3 = performance 50/65/75%, 4 = qualidade 50% */
static const struct lp_pipe *const LP_PIPES[] = {&LP50, &LP65, &LP75, &LQ50, &LPCAP, &VGP, &LH50, &LG50, &MG};   /* 5 captura, 6 vetores do jogo, 7 hibrido, 8 Lossless + Guard */
#define LP_NPIPES 9   /* 9 = MihawkGen + Guard */
#define LP_NVAR 3
static const struct lp_pipe *g_lp = &MG;

static uint64_t lp_img_addr(int i) { return g_va + g_lp->off_images + g_lp->images[i].off; }
static uint64_t g_gen2; static int g_dbl_tbl;   /* 4o buffer de tela (boot3 da Private); 1 = montando as tabelas da lista dupla */
/* texturas do jogo achadas na memoria (-20 vetores de movimento, -21 profundidade): lidas como 32_UINT */
#define NEXT 7   /* 0 vetores, 1 profundidade, 2..5 candidatas a cena sem HUD, 6 a outra candidata a profundidade */
static uint64_t g_ext_addr[NEXT]; static uint32_t g_ext_w[NEXT], g_ext_h[NEXT], g_ext_sw[NEXT], g_ext_desc[NEXT][8], g_ext_fmt[NEXT], g_ext_n[NEXT];
static void lp_image_desc(uint32_t *d, int ref, int k) {
  if (ref == -1) tdesc(d, g_game[1 - k], 3840, 2160, 1, g_disp_fmt, 27);       /* quadro anterior */
  else if (ref == -2) tdesc(d, g_game[k], 3840, 2160, 1, g_disp_fmt, 27);      /* quadro atual */
  else if (ref == -3) tdesc(d, g_dbl_tbl ? g_gen2 : g_gen, 3840, 2160, 1, g_disp_fmt, 27);   /* 3o buffer (quadro gerado); 4o nas tabelas da lista dupla */
  else if (ref <= -20 && ref > -20 - NEXT) {
    int e = -20 - ref;
#ifdef LPZ_HDR_TEST
    if (e == 2 && !access("/data/lpz/nohud", F_OK)) e = NEXT;   /* A/B test: no HUD layer for Guard (black image) */
    if (e < NEXT && g_ext_addr[e]) {
#elif defined(LPZ_HDR_ON)
    if (e == 2 && g_disp_fmt == 50) e = NEXT;   /* HDR: Guard without the HUD layer (the texture picked in HDR is not the HUD: dots) */
    if (e < NEXT && g_ext_addr[e]) {
#else
    if (g_ext_addr[e]) {
#endif
      for (int j = 0; j < 8; j++) d[j] = g_ext_desc[e][j]; }   /* o descritor do proprio jogo (com a compressao) */
    else { const struct lp_image *im = &g_lp->images[g_lp->null_img]; tdesc(d, lp_img_addr(g_lp->null_img), im->w, im->h, 1, 20, im->sw); }
  }
  else { const struct lp_image *im = &g_lp->images[ref]; uint32_t ly = im->fmt >> 16;   /* camadas nos bits altos do formato */
         uint32_t fm = im->fmt & 0xffffu; if (fm == 56 && g_disp_fmt == 50) fm = 50;   /* HDR: cor de 8 bits vira 2_10_10_10 (mesmos 4 bytes) */
         tdesc(d, lp_img_addr(ref), im->w, im->h, ly ? ly : 1, fm, im->sw); }
}
/* layout do RADV: U (uniform) 16 B, P (sampler) 16 B, B (storage buffer) 16 B, T (sampled image) 64 B, I (storage image) 32 B;
 * imagens alinhadas a 32 B */
/* ordem do RADV (radv_descriptor_set.c): duas passadas; na 1a entram as ligacoes com o alinhamento "first"
 * (16 se a ULTIMA ligacao for imagem (32), senao 32), na 2a as outras; cada uma alinhada ao seu tamanho */
static void lp_build_table(uint32_t *t, const struct lp_pass *p, int k) {
  uint32_t at = 0;
  #define LP_ALIGN(c) (((c) == 'T' || (c) == 'I' || (c) == 'S') ? 32u : 16u)
  uint32_t first = p->nbind && LP_ALIGN(p->type[p->nbind - 1]) == 32u ? 16u : 32u;
  for (int pass = 0; pass < 2; pass++)
  for (int i = 0; i < p->nbind; i++) {
    char ty = p->type[i]; int ref = p->ref[i];
    if ((pass == 0) != (LP_ALIGN(ty) == first)) continue;
    if (ty == 'T' || ty == 'I' || ty == 'S') at = (at + 31) & ~31u;
    uint32_t *d = t + at / 4;
    if (ty == 'U') {                                    /* constantes do LSFG (48 bytes cada) */
      uint64_t a = g_va + g_lp->off_const + (uint64_t)(-100 - ref) * 48;
      d[0] = (uint32_t)a; d[1] = (uint32_t)(a >> 32) & 0xffff; d[2] = 48; d[3] = 0x31016facu; at += 16;
    } else if (ty == 'B') {                             /* buffer: do menu (texto + fonte) ou uma imagem nossa usada crua */
      uint64_t a = ref >= 0 ? lp_img_addr(ref) : g_va + g_lp->off_ui; uint32_t sz = ref >= 0 ? g_lp->images[ref].size : 4096 + FONT_LEN;
      d[0] = (uint32_t)a; d[1] = (uint32_t)(a >> 32) & 0xffff; d[2] = sz; d[3] = 0x31016facu; at += 16;
    } else if (ty == 'P') {                             /* sampler linear: 0 borda preta, 1 borda branca, 2 borda (edge) */
      uint32_t clamp = ref == 2 ? 2u : 6u;
      d[0] = clamp | (clamp << 3) | (clamp << 6);
      d[1] = 0x00fff000u; d[2] = 0x09500000u;
      d[3] = ref == 1 ? (2u << 30) : 0u;                /* BORDER_COLOR_TYPE: 0 preto transparente, 2 branco */
      at += 16;
    } else if (ty == 'T') { lp_image_desc(d, ref, k); for (int j = 8; j < 16; j++) d[j] = 0; at += 64; }
    else if (ty == 'S') {                               /* imagem + sampler juntos (MihawkGen): T# em +0, S# linear/clamp em +0x50 */
      lp_image_desc(d, ref, k); for (int j = 8; j < 20; j++) d[j] = 0;
      d[20] = 0x92u; d[21] = 0x00fff000u; d[22] = 0x09500000u; d[23] = 0; at += 0x60;
    }
    else { lp_image_desc(d, ref, k); at += 32; }
  }
}
static uint32_t *lp_emit(uint32_t *at, const struct lp_pass *p, uint64_t table, uint64_t mk, uint32_t val, const uint32_t *push, int npush) {
  const struct lp_kernel *kk = &g_lp->kernels[p->k];
  uint64_t cva = g_va + kk->off;                         /* codigo no inicio da alocacao */
  uint32_t v[16];
  v[0] = kk->lx; v[1] = kk->ly; v[2] = kk->lz;           at = sh(at, 0xb81c, 3, v);
  v[0] = (uint32_t)(cva >> 8); v[1] = (uint32_t)(cva >> 40); at = sh(at, 0xb830, 2, v);
  v[0] = kk->rsrc1; v[1] = kk->rsrc2;                    at = sh(at, 0xb848, 2, v);
  v[0] = 0; v[1] = 0; v[2] = (uint32_t)table;
  if (kk->scratch) {                                     /* transbordo por buffer: base do scratch nos user SGPRs 0-1 */
    uint64_t sb = g_va + g_lp->off_scratch;
    v[0] = (uint32_t)sb; v[1] = ((uint32_t)(sb >> 32) & 0xffffu) | (1u << 31);   /* SWIZZLE_ENABLE */
  }
  int n = 3; for (int i = 0; i < npush; i++) v[n++] = push[i];
  g_push_at = at + 2 + 3;
  at = sh(at, 0xb900, n, v);
  at[0] = 0xc0000000u | (3u << 16) | (0x15u << 8);
  at[1] = p->gx; at[2] = p->gy; at[3] = 1; at[4] = 0x1u | 0x40u | 0x8000u; at += 5;
  at[0] = 0xc0000000u | (0x46u << 8); at[1] = 0x407u; at += 2;
  return barrier(at, mk, val);
}
/* lista de um quadro: k = buffer atual, h = variante de historico (frame % 3); solo = so contador+menu */
/* relogio da GPU (64 bits) gravado quando o trabalho anterior termina: RELEASE_MEM com DATA_SEL = 3 */
static uint32_t *gpu_ts(uint32_t *at, uint64_t a) {
  at[0] = 0xc0000000u | (6u << 16) | (0x49u << 8); at[1] = (5u << 8) | 20u;
  at[2] = 0x60000000u; at[3] = (uint32_t)a; at[4] = (uint32_t)(a >> 32); at[5] = 0; at[6] = 0; at[7] = 0;
  return at + 8;
}
static uint32_t lp_build_stream(uint32_t *w, int k, int h, int solo, uint32_t *ov, uint32_t *ovn, uint32_t *cap) {
  uint64_t mk = g_va + g_lp->off_mark;
  uint32_t *at = w, v[4], val = 0x1000;
  at = barrier(at, mk, val++);
  if (!solo) at = gpu_ts(at, mk + 0x200);              /* tempo: comeco da nossa lista (o jogo ja terminou o quadro) */
  /* ACQUIRE_MEM: invalida os caches escalar (K$, onde ficam as tabelas de descritores), vetorial e GL1,
   * para valer na hora uma tabela refeita pelo injetor (ex.: texturas do jogo achadas depois) */
  at[0] = 0xc0065800u; at[1] = 0; at[2] = 0xffffffffu; at[3] = 0xffffffu; at[4] = 0; at[5] = 0; at[6] = 0xa; at[7] = (1u << 7) | (1u << 8) | (1u << 9); at += 8;
  v[0] = 0; v[1] = 0; v[2] = 0;                         at = sh(at, 0xb810, 3, v);
  v[0] = 0;                                             at = sh(at, 0xb854, 1, v);
  v[0] = 0;                                             at = sh(at, 0xb8a0, 1, v);
  v[0] = 0xffffffffu; v[1] = 0xffffffffu;               at = sh(at, 0xb858, 2, v);
  v[0] = 0; v[1] = 0;                                   at = sh(at, 0xb864, 2, v);
  v[0] = 0; v[1] = 0; v[2] = 0; v[3] = 0;               at = sh(at, 0xb890, 4, v);
  uint64_t save = mk + 0x100;                          /* COMPUTE_TMPRING_SIZE do jogo (guardado e devolvido) */
  if (g_lp->scr_wave && !solo) {
    at[0] = 0xc0044000u; at[1] = 0u | (5u << 8) | (1u << 20); at[2] = 0xb860u >> 2; at[3] = 0;
    at[4] = (uint32_t)save; at[5] = (uint32_t)(save >> 32); at += 6;            /* COPY_DATA registrador -> memoria */
    v[0] = g_lp->scr_waves | ((g_lp->scr_wave >> 10) << 12); at = sh(at, 0xb860, 1, v);
  }
  *ovn = 0; cap[0] = cap[1] = 0; int ts_mid = 0;
  for (uint32_t i = 0; i < g_lp->npasses; i++) {
    const struct lp_pass *p = &g_lp->passes[i];
    if (solo != (p->mode == 4)) continue;
#ifdef LPZ_HDR_ON
    if (g_disp_fmt == 50 && !access("/data/lpz/noguard", F_OK) && p->push[0] == 0xEEEE0001u) {   /* HDR: /data/lpz/noguard leaves the final Guard pass out */
      int gen = 0; for (int j = 0; j < p->nbind; j++) if (p->ref[j] == -3) gen = 1;
      if (gen) continue;
    }
#endif
    if (p->mode == 8 && g_vg_stage >= 2) continue;
    if (p->mode == 9 && g_vg_stage < 2) continue;
    if (p->mode >= 5 && p->mode <= 7 && p->mode != 5 + h) continue;
    uint64_t table = g_va + g_lp->off_tables + ((uint64_t)(k * LP_NVAR + h) * g_lp->npasses + i) * (uint64_t)g_lp->table_sz;
    static const uint32_t zero3[3] = {0, 0, 0};
    int npush = (int)g_lp->kernels[p->k].npush;           /* overlay: 3 push (valores entram a cada quadro) */
    if (!solo && !ts_mid && p->push[0] == 0xEEEE0001u) { at = gpu_ts(at, mk + 0x208); ts_mid = 1; }   /* tempo: comeco da parte com vetores */
    if (p->cap == 2 && g_lp->xpush) { at = lp_emit(at, p, table, mk, val++, g_lp->xpush + 8 * i, npush); continue; }   /* MihawkGen: push fixos */
    if (p->cap && !cap[0]) cap[0] = (uint32_t)(at - w);              /* comeco da secao de captura */
    uint32_t pext[6] = {2560, 1440, 0, 0, 0, 0};
    if (npush > 0 && npush <= 6) for (int j = 0; j < npush; j++) {    /* tamanho da textura do jogo, trocado na hora */
      uint32_t v = p->push[j]; pext[j] = v == 0xEEEE0001u ? g_ext_w[0] : v == 0xEEEE0002u ? g_ext_h[0] : v;
    }
    if (npush == 2 && (p->push[0] & 0xffff0000u) == 0xEEEE0000u) { at = lp_emit(at, p, table, mk, val++, pext, npush); continue; }
    pext[0] = p->push[0] ? p->push[0] : 2560; pext[1] = p->push[1] ? p->push[1] : 1440;   /* push fixo do passe */
    if (npush == 2 && p->ref[0] <= -20 && p->ref[0] >= -21 && !(p->push[0] & 0x80000000u)) {   /* bit 31: push fixo (gravacao) */ int e = -20 - p->ref[0]; if (g_ext_w[e]) { pext[0] = g_ext_w[e]; pext[1] = g_ext_h[e]; } }
    at = lp_emit(at, p, table, mk, val++, npush == 6 ? p->push : npush == 2 ? pext : zero3, npush);   /* boxcopy: 6 push fixos */
    if (p->cap) cap[1] = (uint32_t)(at - w) - cap[0];
    if (npush == 3 && *ovn < 3) ov[(*ovn)++] = (uint32_t)(g_push_at - w);
  }
  if (!solo) at = gpu_ts(at, mk + 0x210);              /* tempo: fim da nossa lista */
  if (g_lp->scr_wave && !solo) {                       /* LOAD_SH_REG: devolve o valor do jogo */
    at[0] = 0xc0035f00u; at[1] = (uint32_t)save; at[2] = (uint32_t)(save >> 32); at[3] = (0xb860u - 0xb000u) >> 2; at[4] = 1; at += 5;
  }
  return (uint32_t)(at - w);
}

/* ---- quadro extra (Private): lista dupla do MihawkGen ----
 * Quando o jogo atrasa, a tela precisaria repetir um quadro. A lista dupla gera DOIS: a rede roda com t = 1/3 (saida
 * no 3o buffer) e de novo com t = 2/3 (saida no 4o). A piramide (down/pool) e feita uma vez so. O Guard final (que
 * supoe t = 1/2) e a captura ficam de fora; o resto (HUD/menu nos quadros reais, profundidade salva) segue igual.
 * Tabelas: as normais (h = 0) e, para os passes que escrevem no quadro gerado, copias com o 4o buffer
 * (em va + MH_OFF_DBL_TABLES + (k * npasses + i) * table_sz). */
static int lp_binds(const struct lp_pass *p, int ref) { for (int j = 0; j < p->nbind; j++) if (p->ref[j] == ref) return 1; return 0; }
static int lp_t_slot(const struct lp_pass *p, uint32_t i) {    /* posicao do t no push fixo (-1: o passe nao usa t) */
  if (p->cap != 2 || !g_lp->xpush) return -1;
  const uint32_t *x = g_lp->xpush + 8 * i; uint32_t np = g_lp->kernels[p->k].npush;
  if (np == 6 && x[3] == 0x3f000000u) return 3;        /* prep de cada nivel: [w, h, primeiro, t, razao, raio] */
  if (np == 7 && x[5] == 0x3f000000u) return 5;        /* final: [W, H, WW, WH, escala, t, 0] */
  return -1;
}
static uint32_t *lp_emit_t(uint32_t *at, const struct lp_pass *p, uint32_t i, uint64_t table, uint64_t mk, uint32_t val, float t) {
  uint32_t x[8]; for (int j = 0; j < 8; j++) x[j] = g_lp->xpush[8 * i + j];
  int ts = lp_t_slot(p, i); if (ts >= 0) memcpy(&x[ts], &t, 4);
  return lp_emit(at, p, table, mk, val, x, (int)g_lp->kernels[p->k].npush);
}
static uint32_t lp_build_dbl(uint32_t *w, int k, uint32_t *ov) {
  uint64_t mk = g_va + g_lp->off_mark;
  uint32_t *at = w, v[4], val = 0x1000;
  if (!g_lp->xpush) return 0;
  uint32_t first_t = g_lp->npasses, last_net = 0;      /* rede: do 1o passe com t ate o ultimo com push fixo */
  for (uint32_t i = 0; i < g_lp->npasses; i++) { const struct lp_pass *p = &g_lp->passes[i];
    if (p->mode == 4) continue;
    if (lp_t_slot(p, i) >= 0 && i < first_t) first_t = i;
    if (p->cap == 2) last_net = i; }
  if (first_t >= g_lp->npasses || last_net < first_t) return 0;
  at = barrier(at, mk, val++);
  at = gpu_ts(at, mk + 0x200);
  at[0] = 0xc0065800u; at[1] = 0; at[2] = 0xffffffffu; at[3] = 0xffffffu; at[4] = 0; at[5] = 0; at[6] = 0xa; at[7] = (1u << 7) | (1u << 8) | (1u << 9); at += 8;
  v[0] = 0; v[1] = 0; v[2] = 0;                         at = sh(at, 0xb810, 3, v);
  v[0] = 0;                                             at = sh(at, 0xb854, 1, v);
  v[0] = 0;                                             at = sh(at, 0xb8a0, 1, v);
  v[0] = 0xffffffffu; v[1] = 0xffffffffu;               at = sh(at, 0xb858, 2, v);
  v[0] = 0; v[1] = 0;                                   at = sh(at, 0xb864, 2, v);
  v[0] = 0; v[1] = 0; v[2] = 0; v[3] = 0;               at = sh(at, 0xb890, 4, v);
  uint64_t save = mk + 0x100;
  if (g_lp->scr_wave) {
    at[0] = 0xc0044000u; at[1] = 0u | (5u << 8) | (1u << 20); at[2] = 0xb860u >> 2; at[3] = 0;
    at[4] = (uint32_t)save; at[5] = (uint32_t)(save >> 32); at += 6;
    v[0] = g_lp->scr_waves | ((g_lp->scr_wave >> 10) << 12); at = sh(at, 0xb860, 1, v);
  }
  uint32_t ovn = 0;
  for (int j = 0; j < 4; j++) ov[j] = 0;
  #define TBL(i)  (g_va + g_lp->off_tables + ((uint64_t)(k * LP_NVAR) * g_lp->npasses + (i)) * (uint64_t)g_lp->table_sz)
  #define TBL4(i) (g_va + MH_OFF_DBL_TABLES + ((uint64_t)k * g_lp->npasses + (i)) * (uint64_t)g_lp->table_sz)
  for (uint32_t i = 0; i < g_lp->npasses; i++) {
    const struct lp_pass *p = &g_lp->passes[i];
    if (p->mode == 4) continue;                          /* so contador+menu (lista "so o jogo") */
    if (p->mode == 8 && g_vg_stage >= 2) continue;
    if (p->mode == 9 && g_vg_stage < 2) continue;
    if (p->mode >= 5 && p->mode <= 7 && p->mode != 5) continue;
    if (p->cap == 1) continue;                            /* captura (diagnostico) */
    int npush = (int)g_lp->kernels[p->k].npush;
    if (p->push[0] == 0xEEEE0001u && lp_binds(p, -3)) continue;   /* Guard final: supoe t = 1/2 */
    if (p->cap == 2) {                                   /* rede e piramide */
      if (i < first_t) { at = lp_emit(at, p, TBL(i), mk, val++, g_lp->xpush + 8 * i, npush); continue; }
      at = lp_emit_t(at, p, i, TBL(i), mk, val++, 1.0f / 3.0f);
      if (i == last_net)                                 /* a rede inteira de novo, t = 2/3, saida no 4o buffer */
        for (uint32_t j = first_t; j <= last_net; j++) { const struct lp_pass *q = &g_lp->passes[j];
          if (q->mode == 4 || q->cap != 2) continue;
          at = lp_emit_t(at, q, j, lp_binds(q, -3) ? TBL4(j) : TBL(j), mk, val++, 2.0f / 3.0f); }
      continue;
    }
    uint32_t pext[6] = {2560, 1440, 0, 0, 0, 0};
    const uint32_t *pp = p->push;
    if (npush == 2) {
      for (int j = 0; j < 2; j++) { uint32_t x = p->push[j]; pext[j] = x == 0xEEEE0001u ? g_ext_w[0] : x == 0xEEEE0002u ? g_ext_h[0] : x; }
      if ((p->push[0] & 0xffff0000u) != 0xEEEE0000u) {
        pext[0] = p->push[0] ? p->push[0] : 2560; pext[1] = p->push[1] ? p->push[1] : 1440;
        if (p->ref[0] <= -20 && p->ref[0] >= -21 && !(p->push[0] & 0x80000000u)) { int e = -20 - p->ref[0]; if (g_ext_w[e]) { pext[0] = g_ext_w[e]; pext[1] = g_ext_h[e]; } }
      }
      pp = pext;
    } else if (npush != 6) { static const uint32_t z3[3] = {0, 0, 0}; pp = z3; }
    for (int copy = 0; copy < (lp_binds(p, -3) ? 2 : 1); copy++) {   /* HUD/menu do quadro gerado: nos dois */
      at = lp_emit(at, p, copy ? TBL4(i) : TBL(i), mk, val++, pp, npush);
      if (npush == 3 && ovn < 4) ov[ovn++] = (uint32_t)(g_push_at - w);
    }
  }
  #undef TBL
  #undef TBL4
  at = gpu_ts(at, mk + 0x210);
  if (g_lp->scr_wave) { at[0] = 0xc0035f00u; at[1] = (uint32_t)save; at[2] = (uint32_t)(save >> 32); at[3] = (0xb860u - 0xb000u) >> 2; at[4] = 1; at += 5; }
  return (uint32_t)(at - w);
}
/* monta e envia as tabelas com o 4o buffer e as 2 listas duplas; publica no estado (0 se nao ha 4o buffer) */
static int upload(pid_t pid, uint64_t va, const void *src, uint64_t len, FILE *f, const char *what);
static int lp_dbl_setup(pid_t pid, FILE *f, struct mh_state *s) {
  s->dbl_words[0] = s->dbl_words[1] = 0; memset(s->dbl_ov, 0, sizeof s->dbl_ov);
  if (!g_gen2 || !g_lp->xpush) return 0;
  uint64_t tb = 2ULL * g_lp->npasses * g_lp->table_sz;
  if (MH_OFF_DBL_TABLES + tb > g_lp->off_images || MH_OFF_DBL < g_lp->off_ui + 4096 + FONT_LEN) { fprintf(f, "quadro extra: sem espaco na alocacao\n"); return 0; }
  uint8_t *tables = calloc(1, tb), *streams = calloc(1, 2 * MH_DBL_SLOT);
  if (!tables || !streams) { free(tables); free(streams); return 0; }
  g_dbl_tbl = 1;
  for (int k = 0; k < 2; k++) for (uint32_t p = 0; p < g_lp->npasses; p++)
    lp_build_table((uint32_t *)(tables + ((uint64_t)k * g_lp->npasses + p) * g_lp->table_sz), &g_lp->passes[p], k);
  g_dbl_tbl = 0;
  uint32_t wds[2];
  for (int k = 0; k < 2; k++) wds[k] = lp_build_dbl((uint32_t *)(streams + k * MH_DBL_SLOT), k, s->dbl_ov[k]);
  int ok = wds[0] && wds[1] && wds[0] * 4 <= MH_DBL_SLOT && wds[1] * 4 <= MH_DBL_SLOT &&
           upload(pid, g_va + MH_OFF_DBL_TABLES, tables, tb, f, "tabelas4") == 0 &&
           upload(pid, g_va + MH_OFF_DBL, streams, 2 * MH_DBL_SLOT, f, "duplas") == 0;
  free(tables); free(streams);
  fprintf(f, "quadro extra: listas duplas %u %u palavras ok=%d\n", wds[0], wds[1], ok);
  if (!ok) return 0;
  s->dbl_words[0] = wds[0]; s->dbl_words[1] = wds[1]; s->off_dbl = MH_OFF_DBL;
  return 1;
}
