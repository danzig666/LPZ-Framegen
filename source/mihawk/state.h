/* Menoli mihawk - MihawkGen rodando dentro do GTA VI. Estado compartilhado blob <-> injetor. */
#pragma once
#include <stdint.h>
#define MH_STATE_ADDR 0xEBC7000ULL
#define MH_BLOB_ADDR  0x9369800ULL
#define MH_MAGIC      0x38304C4F4E454D4DULL /* "MMENOL08" */
#define MH_FMT_ADDR   (0x400000ULL + 0xE7BBA94)
#define MH_OFF_STREAM 0x70000ULL            /* igual a MP_OFF_STREAM do pipe.h */
#define MH_STREAM_SLOT 0x8000ULL            /* streams: k=0, k=1, foto */
#define MH_PAD_GOT    (0x400000ULL + 0xa3ea780)
#define MH_OFF_UI     0xC0000ULL            /* igual a MP_OFF_UI */
#define MH_UI_ROWS 16
#define MH_UI_COLS 44
#define MH_UI_BYTES (64 + MH_UI_ROWS * MH_UI_COLS + MH_UI_ROWS)
#define MH_DONE_VALUE 0x600DF00Du
struct mh_state {
  uint64_t magic;
  uint64_t fn_dmsize, fn_alloc, fn_map, fn_munmap, fn_release, fn_setflip, fn_submit;
  uint64_t size;                         /* bytes a alocar */
  uint64_t calls, gen_frames, skip_space, skip_bad, skip_idx;
  int32_t stage, req_stop, mode, after_stop;
  int32_t rc_alloc, rc_map, rc_submit, rc_munmap, rc_release, fmt;
  int64_t phys; uint64_t va;
  uint32_t slot_words[8], last_words;    /* palavras de cada lista (slot) */
  uint32_t snap_idx, pad;
  uint64_t fn_mmap, stg;                 /* area de passagem (memoria comum, 1 MiB) */
  int32_t rc_stg, rc_stg_unmap;
  uint64_t copy_off, copy_len;           /* pedido: copiar stg[0..len) para va+off */
  uint32_t copy_seq, copy_done;
  int32_t gen_idx, wait_rc;              /* indice do 3o buffer de tela */
  uint64_t fn_wait, skip_wait;           /* sceAgcDriverWaitUntilSafeForRendering */
  uint64_t fn_fliprate; int32_t rate_set, rc_rate, rc_rate_back, pad5;   /* sceVideoOutSetFlipRate */
  /* contador de FPS na tela */
  uint32_t ov_on, ov_real10, ov_tela10, pad6;
  uint32_t slot_ov[8][3];                /* [slot][overlay j]: posicao (palavras) dos 3 parametros */
  /* diagnostico de ritmo: por chamada do flip, rdtsc + sceVideoOutGetFlipStatus */
  uint64_t fn_flipstatus; uint32_t ring_i, pad7;
  /* limitador de fila (latencia): antes do quadro, espera ate pendentes <= fila_max (0 = desligado) */
  uint64_t fn_usleep; int32_t fila_max, pad8; uint64_t lat_waits, lat_wait_us, lat_timeouts;
  struct { uint64_t tsc, flips, last_flip_tsc; uint32_t pending, curbuf, idx, gcq, wait_us, pend_after; } ring[32];
  /* controle: gancho no scePadReadState do jogo (GOT 0xa3ea780) */
  uint64_t fn_padread; uint32_t pad_buttons, pad_seq, pad_or, menu_open, pad_masked, pad_rc;
  uint8_t pad_sticks[4];
  /* menu (Menoli): frame gen liga/desliga, combinacoes que o jogo nao ve, nitidez, texto do menu */
  int32_t fg_on, rate_mode;              /* rate_mode: 0 = nao mexido, 1 = 60 Hz, 2 = 30 Hz */
  uint32_t mask_c1, mask_c2;             /* combinacoes (3 botoes): com todas apertadas o jogo recebe o controle parado */
  uint32_t slot_rc[8], rc_scale;         /* RCAS: posicao do push em cada slot e valor (float) */
  /* listas: ao vivo = slot k * nvar + (hist % nvar); "so o jogo" = solo0 + k; foto = slot 2 (MihawkGen) */
  uint64_t off_stream, off_ui;
  uint32_t nvar, hist, solo0, pipe_kind;  /* pipe_kind: 0 MihawkGen, 1..3 LSFG (fluxo 50/65/75%) */
  int32_t use_ib, pad9;                  /* 1: a lista entra por INDIRECT_BUFFER (4 palavras) */
  uint32_t solo_frames;
  /* espaco na lista do jogo (palavras) a cada quadro, e a estrutura da lista (para achar o pedido de espaco) */
  uint32_t sp_hist[16], sp_min, margin;   /* sp_hist[i]: quadros com espaco em [i*1024, (i+1)*1024) */
  uint64_t cb_dump[16]; uint32_t cb_dumped, use_grow;   /* use_grow: pede mais espaco pela rotina do proprio jogo */
  uint32_t grow_calls, grow_ok;
  /* captura (diagnostico): secao da lista que so roda quando cap_req; fora disso vira NOP */
  uint32_t slot_cap[8][2];                /* [slot]: posicao e tamanho (palavras) da secao */
  uint32_t cap_req, cap_done;
  /* quadro extra (Private): quando o jogo atrasa, 2 quadros gerados (t = 1/3 no 3o buffer, 2/3 no 4o) em vez de 1.
   * Listas proprias em va + off_dbl + k * MH_DBL_SLOT (as 8 listas normais ficam como estao). */
  uint64_t off_dbl, dbl_ticks;           /* dbl_ticks: uma atualizacao da tela (16,67 ms) em rdtsc */
  int64_t dbl_acc;                       /* saldo: tempo do jogo - tempo coberto pelas trocas enviadas (rdtsc) */
  uint32_t dbl_words[2], dbl_ov[2][4];
  int32_t gen_idx2, dbl_on;              /* gen_idx2: indice do 4o buffer (-1 = nao ha) */
  uint32_t dbl_pend_max, dbl_frames;     /* so dobra se a fila estiver em ate dbl_pend_max trocas pendentes */
  uint8_t ui[MH_UI_BYTES];               /* copiado para va + MH_OFF_UI a cada quadro */
#ifdef LPZ_HDR_ON
  /* display reset: the game can free and recreate its display buffers (0x44a2e60, requested through 0xE3BDD40).
   * The blob skips frame generation while the request is set or the game's table no longer holds game_buf. */
  uint64_t game_buf[2];
  uint32_t reset_seen, reset_paused;
  uint32_t reg_base, pad10;              /* boot3's count of later registrations (cave state +0x24) when the tables were built */
#endif
};
#define MH_CAVE_REGS  (0x400000ULL + 0xE7C7F00 + 0x24)   /* boot3: registrations after the first (every re-registration) */
#define MH_TABLE_ADDR (0x400000ULL + 0xE3BEE20)   /* the game's display-buffer table (32-byte records) */
#define MH_RESET_REQ  (0x400000ULL + 0xE3BDD40)   /* the game's display-reset request flag (byte) */
#define MH_STG_SIZE 0x100000ULL
#define MH_DBL_SLOT 0x10000ULL
#define MH_OFF_DBL 0x100000ULL           /* listas duplas (2 x 64 KB) */
#define MH_OFF_DBL_TABLES 0x120000ULL    /* tabelas dos passes que escrevem no 4o buffer */
_Static_assert(sizeof(struct mh_state) <= 0xF00, "estado grande demais");
