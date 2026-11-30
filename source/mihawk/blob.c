/* Menoli mihawk - rotina injetada no gancho do flip (0x852213b).
 * O injetor monta tudo (codigo, pesos, descritores e as listas de comandos prontas) na
 * memoria que esta rotina aloca. Aqui so:
 *   modo 1 (foto):    envia a lista "foto" uma vez com sceAgcDriverSubmitDcb;
 *   modo 2 (ao vivo): copia a lista do quadro (k = buffer atual) para a DCB do jogo, flipa o
 *                     buffer anterior (agora com o quadro gerado) e depois o flip original. */
#include "state.h"
typedef int (*fn_alloc_t)(int64_t, int64_t, uint64_t, uint64_t, int, int64_t *);
typedef int (*fn_map_t)(void **, uint64_t, int, int, int64_t, uint64_t);
typedef uint64_t (*fn_dmsize_t)(void);
typedef int (*fn_munmap_t)(void *, uint64_t);
typedef int (*fn_release_t)(int64_t, uint64_t);
typedef void *(*fn_mmap_t)(void *, uint64_t, int, int, int, int64_t);
struct agc_submit { void *words; uint32_t word_count; uint8_t flag; uint8_t pad[3]; };
typedef int (*fn_submit_t)(struct agc_submit *);
typedef void *(*fn_setflip_t)(void *, int, int, unsigned, int64_t);
typedef uint32_t (*fn_wait_t)(uint32_t **, uint32_t, uint32_t, uint32_t, int);
typedef int (*fn_rate_t)(int, int);
typedef int (*fn_fstat_t)(int, uint64_t *);
typedef int (*fn_usleep_t)(unsigned);
typedef int (*fn_padread_t)(int, uint8_t *);
typedef int (*fn_grow_t)(void *, uint32_t, void *);   /* rotina do jogo para lista cheia: (lista, palavras, contexto) */
struct agc_cb { uint32_t *bottom, *top, *up, *down; };

static __attribute__((noinline)) void mh_setup(struct mh_state *s) {
  s->stage = 1;
  s->fmt = *(volatile uint8_t *)MH_FMT_ADDR;
#ifdef LPZ_HDR_ON
  if (s->fmt != 28 && s->fmt != 24) { s->stage = -4; return; }   /* HDR test: 24 (10 bits) also runs */
#else
  if (s->fmt != 28) { s->stage = -4; return; }   /* so SDR (28). HDR (24): buffers e texturas do jogo mudam (ainda nao suportado) */
#endif
  uint64_t pool = ((fn_dmsize_t)s->fn_dmsize)();
  int64_t phys = 0;
  s->rc_alloc = ((fn_alloc_t)s->fn_alloc)(0, (int64_t)pool, s->size, 0x200000, 12, &phys);
  s->phys = phys;
  if (s->rc_alloc < 0) { s->stage = -1; return; }
  void *va = 0;
  s->rc_map = ((fn_map_t)s->fn_map)(&va, s->size, 0x33, 0, phys, 0x200000);
  s->va = (uint64_t)va;
  if (s->rc_map < 0) { ((fn_release_t)s->fn_release)(phys, s->size); s->stage = -2; return; }
  void *stg = ((fn_mmap_t)s->fn_mmap)(0, MH_STG_SIZE, 3, 0x1002, -1, 0);   /* PROT_RW, MAP_ANON|MAP_PRIVATE */
  s->stg = (uint64_t)stg;
  if (!stg || (int64_t)s->stg == -1) { s->rc_stg = -1; s->stg = 0; }
  s->stage = 3;                 /* o injetor preenche a memoria (via stg) e passa para o stage 5 */
}
static __attribute__((noinline)) void mh_snapshot(struct mh_state *s, int idx) {
  uint32_t *w = (uint32_t *)(s->va + s->off_stream + 2 * MH_STREAM_SLOT);
  (void)idx;
  struct agc_submit d = { w, s->slot_words[2], 0, {0, 0, 0} };
  s->rc_submit = ((fn_submit_t)s->fn_submit)(&d);
  s->stage = s->rc_submit == 0 ? 6 : -3;
}
static __attribute__((noinline)) int mh_live(struct mh_state *s, struct agc_cb *cb, int idx, int handle, int solo, int dbl) {
  if (idx < 0 || idx > 1) { s->skip_idx++; return 0; }
  { const uint64_t *a = (const uint64_t *)s->ui; uint64_t *b = (uint64_t *)(s->va + s->off_ui);   /* texto do menu */
    for (uint32_t i = 0; i < (MH_UI_BYTES + 7) / 8; i++) b[i] = a[i]; }
  uint32_t nv = s->nvar ? s->nvar : 1;
  uint32_t slot = solo ? s->solo0 + (uint32_t)idx : (uint32_t)idx * nv + s->hist % nv;
  if (slot >= 8) return 0;
  uint32_t *up = cb->up, n = dbl ? s->dbl_words[idx] : s->slot_words[slot];
  if (!n) return 0;
  if (!up || !cb->down || up < cb->bottom || up > cb->down) { s->skip_bad++; return 0; }
  if (!s->cb_dumped) { const uint64_t *c = (const uint64_t *)cb; for (int i = 0; i < 16; i++) s->cb_dump[i] = c[i]; s->cb_dumped = 1; }
  { uint64_t sp = (uint64_t)(cb->down - up); uint32_t b = (uint32_t)(sp >> 10); s->sp_hist[b > 15 ? 15 : b]++;
    if (!s->sp_min || sp < s->sp_min) s->sp_min = (uint32_t)sp; }
  uint32_t need = (s->use_ib ? 4u : n) + (dbl ? 64 : 32) + (s->margin ? s->margin : 512);
  if ((uint64_t)(cb->down - up) < need && s->use_grow) {             /* como o jogo faz: pede um bloco novo */
    uint64_t fn = ((uint64_t *)cb)[4], ctx = ((uint64_t *)cb)[5];
    if (fn >= 0x400000ULL && fn < 0x9400000ULL && ctx) {
      s->grow_calls++;
      ((fn_grow_t)fn)(cb, need, (void *)ctx);
      up = cb->up;
      if (up && cb->down && up >= cb->bottom && up <= cb->down && (uint64_t)(cb->down - up) >= need) s->grow_ok++;
    }
  }
  if (!up || !cb->down || up < cb->bottom || up > cb->down) { s->skip_bad++; return 0; }
  if ((uint64_t)(cb->down - up) < need) { s->skip_space++; return 0; }
  /* espera o 3o buffer sair da tela/fila antes de gravar nele (o mesmo que o jogo faz nos dele) */
  uint32_t *w = up;
  if (s->fn_wait && !solo) {
    uint32_t rc = ((fn_wait_t)s->fn_wait)(&w, 32, 0, (uint32_t)handle, s->gen_idx);
    s->wait_rc = (int32_t)rc;
    if (rc != 0 || w != up + 32) { s->skip_wait++; return 0; }
    if (dbl) {                                     /* o 4o buffer tambem tem que ter saido da tela/fila */
      rc = ((fn_wait_t)s->fn_wait)(&w, 32, 0, (uint32_t)handle, s->gen_idx2);
      if (rc != 0 || w != up + 64) { s->skip_wait++; cb->up = up + 32; return 0; }   /* a 1a espera ja esta na lista: fica (inofensiva) */
    }
  }
  uint64_t src_va = dbl ? s->va + s->off_dbl + (uint64_t)idx * MH_DBL_SLOT : s->va + s->off_stream + (uint64_t)slot * MH_STREAM_SLOT;
  uint32_t *src = (uint32_t *)src_va;
  /* lista por ponteiro (IB): os valores do quadro vao direto na lista que esta na memoria da GPU */
  uint32_t *dst = s->use_ib ? src : w;
  if (!s->use_ib) for (uint32_t i = 0; i < n; i++) w[i] = src[i];
  for (int j = 0; j < (dbl ? 4 : 3); j++) {        /* contador de FPS: valores do segundo anterior */
    uint32_t o = dbl ? s->dbl_ov[idx][j] : s->slot_ov[slot][j];
    if (o && o + 2 < n) { dst[o] = s->ov_real10; dst[o + 1] = s->ov_tela10; dst[o + 2] = s->ov_on; }
  }
  if (!dbl && s->slot_rc[slot] && s->slot_rc[slot] < n) dst[s->slot_rc[slot]] = s->rc_scale;
  if (!dbl) { uint32_t co = s->slot_cap[slot][0], cl = s->slot_cap[slot][1];      /* captura: so no quadro pedido */
    if (co && cl >= 2 && co + cl <= n && !s->use_ib) {
      if (s->cap_req && !solo) { s->cap_req = 0; s->cap_done++; }
      else dst[co] = 0xc0001000u | ((cl - 2) << 16);                   /* NOP que pula a secao */
    } }
  if (!solo) s->hist++;
  if (s->use_ib) {                                 /* INDIRECT_BUFFER: 4 palavras na lista do jogo */
    __asm__ volatile("sfence" ::: "memory");
    w[0] = 0xc0023f00u; w[1] = (uint32_t)src_va; w[2] = (uint32_t)(src_va >> 32) & 0xffffu; w[3] = n | (1u << 23);
    cb->up = w + 4;
  } else cb->up = w + n;
  s->last_words = (uint32_t)(cb->up - up);
  return 1;
}
static __attribute__((noinline)) void mh_copy(struct mh_state *s) {
  if (s->stg && s->copy_len <= MH_STG_SIZE && s->copy_off + s->copy_len <= s->size) {
    const uint64_t *src = (const uint64_t *)s->stg; uint64_t *dst = (uint64_t *)(s->va + s->copy_off);
    for (uint64_t i = 0; i < s->copy_len / 8; i++) dst[i] = src[i];
  }
  s->copy_done = s->copy_seq;
}
static __attribute__((noinline)) void mh_teardown(struct mh_state *s) {
  if (s->stg) { s->rc_stg_unmap = ((fn_munmap_t)s->fn_munmap)((void *)s->stg, MH_STG_SIZE); s->stg = 0; }
  s->rc_munmap = ((fn_munmap_t)s->fn_munmap)((void *)s->va, s->size);
  s->rc_release = ((fn_release_t)s->fn_release)(s->phys, s->size);
  s->stage = 9;
}

/* scePadReadState do jogo: guarda os botoes; com o menu aberto o jogo recebe o controle parado */
__attribute__((section(".text.pad")))
int mh_pad(int handle, uint8_t *data) {
  struct mh_state *s = (struct mh_state *)MH_STATE_ADDR;
  int rc = ((fn_padread_t)s->fn_padread)(handle, data);
  s->pad_rc = (uint32_t)rc;
  if (rc == 0 && data) {
    uint32_t b = *(uint32_t *)data;
    s->pad_buttons = b; s->pad_or |= b; s->pad_seq++;
    for (int i = 0; i < 4; i++) s->pad_sticks[i] = data[4 + i];
    if (s->menu_open || (s->mask_c1 && (b & s->mask_c1) == s->mask_c1) || (s->mask_c2 && (b & s->mask_c2) == s->mask_c2)) {
      *(uint32_t *)data = b & 0x80000000u;
      data[4] = data[5] = data[6] = data[7] = 0x80; data[8] = data[9] = 0;
      s->pad_masked++;
    }
  }
  return rc;
}
__attribute__((section(".text.entry")))
void *mh_flip(void *dcb, int handle, int idx, unsigned mode, int64_t arg) {
  struct mh_state *s = (struct mh_state *)MH_STATE_ADDR;
  s->calls++;
  if (s->magic == MH_MAGIC) {
    if (s->stage == 0) mh_setup(s);
    else if (s->stage == 3 && s->copy_seq != s->copy_done) mh_copy(s);
    else if (s->stage == 5 && !s->req_stop) {
      if (s->copy_seq != s->copy_done) mh_copy(s);   /* envio com a frame gen ligada (tabelas refeitas) */
#ifdef LPZ_HDR_ON
      if (s->game_buf[0]) {                          /* display reset requested or done: only the game's own frame */
        const volatile uint64_t *tb = (const volatile uint64_t *)MH_TABLE_ADDR;
        if (*(const volatile uint8_t *)MH_RESET_REQ || tb[0] != s->game_buf[0] || tb[4] != s->game_buf[1] ||
            *(const volatile uint32_t *)MH_CAVE_REGS != s->reg_base) {
          if (!s->reset_paused) s->reset_seen++;
          s->reset_paused = 1;
          goto pass;
        }
        s->reset_paused = 0;
      }
#endif
      if (s->mode == 1) mh_snapshot(s, idx);
      else {
        int late = 0;                               /* o jogo atrasou: dois quadros gerados em vez de um */
        if (s->fn_flipstatus) {                     /* diagnostico de ritmo + limitador de fila */
          uint64_t st[16]; for (int q = 0; q < 16; q++) st[q] = 0;
          uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
          ((fn_fstat_t)s->fn_flipstatus)(handle, st);
          uint32_t r = s->ring_i++ & 31;
          uint64_t now = ((uint64_t)hi << 32) | lo, before = s->ring[(r - 1) & 31].tsc;
          s->ring[r].tsc = now; s->ring[r].flips = st[0]; s->ring[r].last_flip_tsc = st[2];
          s->ring[r].gcq = (uint32_t)st[6]; s->ring[r].pending = (uint32_t)(st[6] >> 32); s->ring[r].curbuf = (uint32_t)st[7]; s->ring[r].idx = (uint32_t)idx;
          uint32_t waited = 0, pend = (uint32_t)(st[6] >> 32);
          /* conta corrente da tela: cada entrega do jogo traz 2 trocas (2 atualizacoes); se o jogo demorou mais que isso,
           * o saldo cresce; passando de 3/4 de atualizacao, entra o quadro extra (3 trocas) e o saldo desconta uma */
          if (s->dbl_on && s->dbl_ticks && before && s->fg_on) {
            int64_t v = (int64_t)s->dbl_ticks, dt = (int64_t)(now - before);
            int64_t acc = dt > 6 * v ? 0 : s->dbl_acc + dt - 2 * v;          /* pausa/carregamento: zera */
            if (acc > 2 * v) acc = 2 * v;
            if (acc < -2 * v) acc = -2 * v;
            if (acc > v * 3 / 4 && pend <= s->dbl_pend_max) late = 1;
            s->dbl_acc = acc;
          } else s->dbl_acc = 0;
          int32_t lim = s->fg_on ? s->fila_max : (s->fila_max + 1) / 2;   /* sem frame gen: 1 troca por quadro */
          if (lim > 0 && s->fn_usleep && s->rate_mode) {
            while ((int32_t)pend > lim && waited < 40000) {
              ((fn_usleep_t)s->fn_usleep)(500); waited += 500;
              for (int q = 0; q < 16; q++) st[q] = 0;
              ((fn_fstat_t)s->fn_flipstatus)(handle, st); pend = (uint32_t)(st[6] >> 32);
            }
            if (waited) { s->lat_waits++; s->lat_wait_us += waited; if (waited >= 40000) s->lat_timeouts++; }
          }
          s->ring[r].wait_us = waited; s->ring[r].pend_after = pend;
        }
        int want = s->fg_on ? 1 : 2;                 /* frame gen: trocas a 60 Hz; sem: 30 Hz (como o jogo) */
        if (s->fn_fliprate && s->rate_mode != want) { s->rc_rate = ((fn_rate_t)s->fn_fliprate)(handle, want == 1 ? 0 : 1); s->rate_mode = want; s->rate_set = 1; }
        if (s->fg_on) {
          if (late && s->gen_idx2 >= 0 && idx >= 0 && idx <= 1 && s->dbl_words[idx] && mh_live(s, (struct agc_cb *)dcb, idx, handle, 0, 1)) {
            s->gen_frames += 2; s->dbl_frames++; s->dbl_acc -= (int64_t)s->dbl_ticks;
            ((fn_setflip_t)s->fn_setflip)(dcb, handle, s->gen_idx, mode, arg);    /* t = 1/3 no 3o buffer */
            ((fn_setflip_t)s->fn_setflip)(dcb, handle, s->gen_idx2, mode, arg);   /* t = 2/3 no 4o buffer */
          } else if (mh_live(s, (struct agc_cb *)dcb, idx, handle, 0, 0)) {
            s->gen_frames++;
            ((fn_setflip_t)s->fn_setflip)(dcb, handle, s->gen_idx, mode, arg);   /* quadro gerado no 3o buffer */
          }
        } else if (mh_live(s, (struct agc_cb *)dcb, idx, handle, 1, 0)) s->solo_frames++;
      }
    } else if (s->req_stop && (s->stage == 3 || s->stage == 5 || s->stage == 6 || s->stage == -3)) {
      if (s->rate_mode == 1 && s->fn_fliprate) { s->rc_rate_back = ((fn_rate_t)s->fn_fliprate)(handle, 1); s->rate_mode = 2; }   /* volta a 30 Hz */
      if (++s->after_stop >= 8) mh_teardown(s);
    }
  }
#ifdef LPZ_HDR_ON
pass:
#endif
  return ((fn_setflip_t)s->fn_setflip)(dcb, handle, idx, mode, arg);
}
