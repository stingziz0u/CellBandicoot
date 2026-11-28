/* shim.c -- host test start-up: heap and game stack below 2 GB (as on the
 * console), and a one-line report when the game crashes. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>
#include <ucontext.h>
#include <sys/mman.h>
extern int host_main(int, char **);
static int c; static char **v; static ucontext_t mc, gc;
static void run(void) { host_main(c, v); fflush(stdout); _exit(0); }
static void segv(int s, siginfo_t *i, void *u) {
  fflush(stdout);
#ifdef __powerpc64__
  ucontext_t *x = u;
  fprintf(stderr, "CRASH sig %d addr %p nip %lx lr %lx\n", s, i->si_addr, x->uc_mcontext.gp_regs[32], x->uc_mcontext.gp_regs[36]);
#else
  fprintf(stderr, "CRASH sig %d addr %p eip %x\n", s, i->si_addr, (unsigned)((ucontext_t*)u)->uc_mcontext.gregs[REG_EIP]);
#endif
  _exit(139);
}
int main(int argc, char **argv) {
  static char alt[65536];
  stack_t ss = { .ss_sp = alt, .ss_size = sizeof alt };
  struct sigaction sa; memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = segv; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigaltstack(&ss, 0); sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGFPE, &sa, 0); sigaction(SIGILL, &sa, 0);
  mallopt(M_MMAP_MAX, 0);
  void *st = mmap((void*)0x30000000, 8<<20, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED, -1, 0);
  if (st == MAP_FAILED) { perror("mmap"); return 1; }
  c = argc; v = argv;
  getcontext(&gc); gc.uc_stack.ss_sp = st; gc.uc_stack.ss_size = 8<<20; gc.uc_link = &mc;
  makecontext(&gc, run, 0); swapcontext(&mc, &gc);
  return 0;
}
