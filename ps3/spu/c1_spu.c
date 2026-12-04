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

static uint32_t taken[4] __attribute__((aligned(16)));

int main(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4)
{
  uint32_t ea;
  c1_vjob_t *j = &job.j;

  (void)a1; (void)a2; (void)a3; (void)a4;
  for (;;) {
    ea = spu_read_in_mbox();
    if (ea == 0) break;
    dma_in(&job, ea, 256);
    /* taken: the job's seq at raw[244] (a job not answered: did an SPU get
       it? ps3_spu.c's log) */
    taken[1] = j->seq;
    mfc_put(&taken[1], ea + 244, 4, TAG, 0, 0);
    dma_wait();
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
  spu_writech(SPU_WrOutMbox, 0);
  spu_stop(0x102);                /* spu_thread_exit */
  return 0;
}
