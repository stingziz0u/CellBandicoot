/* CellBandicoot: the SPUs' program (ps3/source/ps3_spu.c starts it on each).
 *
 * Each SPU waits for a job's address in its mailbox, reads the job (256
 * bytes, c1_vjob_t), reads its input, works it out with the same code as the
 * PPU (src/pc/gfx/c1_vtx.c: the frame's vertices; c1_spu_audio.c: the
 * music's voices), writes the output back and last the job's sequence
 * number into its last 16 bytes (the PPU waits for it). Address 0: exit.
 *
 * Memory (256 KB in all): the program and its stack, then the buffers below.
 */
#include <stdint.h>
#include <string.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>

#include "c1_vtx.h"
#include "c1_spu_audio.h"

#define MAXV 3072                 /* a model's vertices (ps3_spu.c sends no more) */

static c1_vslot_t job __attribute__((aligned(128)));
static uint8_t in_buf[MAXV * 8 + 128] __attribute__((aligned(128)));
static uint8_t next_buf[MAXV * 6 + 128] __attribute__((aligned(128)));
static uint8_t out_buf[MAXV * 32] __attribute__((aligned(128)));
static uint32_t done[4] __attribute__((aligned(16)));

#define TAG 1

static void dma_wait(void)
{
  mfc_write_tag_mask(1 << TAG);
  mfc_read_tag_status_all();
}

/* size bytes from ea (any alignment) into ls; returns where they start */
static void *dma_in(void *ls, uint32_t ea, uint32_t size)
{
  uint32_t a = ea & ~15u, off = ea & 15u, n = (off + size + 15) & ~15u, k, c;
  uint8_t *p = (uint8_t *)ls;

  for (k = 0; k < n; k += c) {
    c = n - k > 16384 ? 16384 : n - k;
    mfc_get(p + k, a + k, c, TAG, 0, 0);
  }
  dma_wait();
  return p + off;
}

/* size bytes (rounded up to 16) to ea (16-aligned) */
static void dma_out(const void *ls, uint32_t ea, uint32_t size)
{
  uint32_t n = (size + 15) & ~15u, k, c;
  const uint8_t *p = (const uint8_t *)ls;

  for (k = 0; k < n; k += c) {
    c = n - k > 16384 ? 16384 : n - k;
    mfc_put((volatile void *)(p + k), ea + k, c, TAG, 0, 0);
  }
  dma_wait();
}

/* the stream of float samples a voice reads, the voices and the mix
   (c1_spu_audio.c) */
void *C1A_SpuFetch(void *ls, uint32_t ea, uint32_t size) { return dma_in(ls, ea, size); }
void C1A_SpuPut(const void *ls, uint32_t ea, uint32_t size) { dma_out(ls, ea, size); }

/* The job's claim word (raw[244], c1_vtx.h's C1V_CLAIM): its seq while no
   one has it, 0 once taken. The mailbox only says where to look: the PPU
   may have taken the job itself (PS3_Spu_Wait: a job no SPU had started),
   then this SPU leaves it. Atomic on the slot's second 128 bytes (getllar /
   putllc, the PPU's lwarx/stwcx on the same line). Returns the seq taken,
   0 if someone else has it. */
static uint8_t line[128] __attribute__((aligned(128)));

static uint32_t claim(uint32_t ea)
{
  volatile uint32_t *w = (volatile uint32_t *)&line[244 - 128];
  uint32_t seq;

  for (;;) {
    mfc_getllar(line, ea + 128, 0, 0);
    (void)mfc_read_atomic_status();
    seq = *w;
    if (seq == 0) return 0;
    *w = 0;
    mfc_putllc(line, ea + 128, 0, 0);
    if ((mfc_read_atomic_status() & MFC_PUTLLC_STATUS) == 0) return seq;   /* ours */
  }
}

/* one job: taken (claim), read, worked out, written back, done */
static void run_slot(uint32_t ea)
{
  c1_vjob_t *j = &job.j;

  if (!claim(ea)) return;              /* the PPU or another SPU has it */
  dma_in(&job, ea, 256);
  if (j->kind == C1V_WORLD) {
    void *in = dma_in(in_buf, j->ea_in, j->n * 8);
    C1V_Run(j, in, 0, out_buf);
    dma_out(out_buf, j->ea_out, j->n * sizeof(c1_wv_t));
  }
  else if (j->kind == C1V_SVTX || j->kind == C1V_CVTX) {
    void *in = dma_in(in_buf, j->ea_in, j->n * 6);
    void *nx = j->has_next ? dma_in(next_buf, j->ea_next, j->n * 6) : 0;
    C1V_Run(j, in, nx, out_buf);
    dma_out(out_buf, j->ea_out, j->n * sizeof(c1_ov_t));
  }
  else if (j->kind == C1A_MIX) {
    C1A_SpuRun((const c1_ajob_t *)j, in_buf, out_buf);
  }
  done[0] = j->seq; done[1] = done[2] = done[3] = 0;
  mfc_putf(done, ea + 240, 16, TAG, 0, 0);   /* fenced: after the outputs */
  dma_wait();
}

/* A batch (patch 49; ps3_spu.c's PS3_Spu_Kick): the address of its
   descriptor with bit 0 set. Every SPU goes through all its slots, each
   taking the ones no one has yet (claim): the frame's world jobs shared as
   they come, not 4 to a mailbox (patch 48's log: 16 a frame on the SPUs,
   the other 26 on the PPU). */
static uint32_t batch[4] __attribute__((aligned(16)));   /* ea of the slots, count, stride */

int main(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4)
{
  uint32_t ea, i;

  (void)a1; (void)a2; (void)a3; (void)a4;
  for (;;) {
    ea = spu_read_in_mbox();
    if (ea == 0) break;
    if (ea & 1) {
      dma_in(batch, ea & ~1u, 16);
      for (i = 0; i < batch[1] && i < 1024; i++) run_slot(batch[0] + i * batch[2]);
      continue;
    }
    run_slot(ea);
  }
  spu_writech(SPU_WrOutMbox, 0);
  spu_stop(0x102);                /* spu_thread_exit */
  return 0;
}
