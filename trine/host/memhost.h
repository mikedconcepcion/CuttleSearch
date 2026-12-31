/* CuttleSearch: a host that keeps a VM's standard streams in memory. It answers READ on
 * handle 0 from a byte buffer and WRITE on handles 1 and 2 into a growing one (Trine SPEC §11.5). Any other request
 * is answered UNSUPPORTED, since a request never traps the guest (§11.1). Only the public API is used. */
#ifndef MEMHOST_H
#define MEMHOST_H

#include "trine.h"
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *in;          /* standard input: in[in_pos .. in_n) is still to be read */
    size_t in_n, in_pos;
    uint8_t *out;               /* standard output, grown with realloc; the caller frees it */
    size_t out_n, out_cap;
    int pause;                  /* at the end of input, pause at the READ instead of answering 0 (end of input) */
} MemIO;

/* Run the VM from its entry (fresh = 1), or answer the READ it is paused at from io->in and go on (fresh = 0),
 * until it halts, traps, or pauses. Returns the trap: TRAP_NONE when it halted, TRAP_HOST when it is paused at a
 * READ with no input left (io->pause), any other trap as it stopped. */
int mem_run(TrineVM *vm, const TrineImage *img, MemIO *io, int fresh);

/* A program image (a .tbin) and, unless jit is 0, its compiled code. 0, or -1 with the reason in err. */
int prog_open(const uint8_t *tbin, size_t n, int jit, TrineImage **img, TrineJit **j, char *err, size_t errn);

#endif
