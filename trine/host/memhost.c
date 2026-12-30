/* CuttleSearch: a VM's standard streams in host memory (memhost.h). */
#include "memhost.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { K_READ = 1, K_WRITE = 2 };
enum { E_BAD_HANDLE = -2, E_BAD_REQUEST = -3, E_IO = -6, E_UNSUPPORTED = -7 };

/* The buffer a READ or WRITE names: a live reference whose object holds at least `count` bytes (§11.5). A
 * READ's is written, so it passes the check a store passes (memory lent read-only is refused). */
static uint8_t *buffer(TrineVM *vm, int64_t ref, int64_t count, int written)
{
    void *p; uint32_t n;
    if ((written ? trine_host_get_w(vm, ref, &p, &n) : trine_host_get(vm, ref, &p, &n)) || count < 0 ||
        (uint64_t)count > n) return NULL;
    return p;
}

static int64_t do_write(TrineVM *vm, MemIO *io, int64_t h, int64_t ref, int64_t count)
{
    if (h != 1 && h != 2) return E_BAD_HANDLE;
    uint8_t *p = buffer(vm, ref, count, 0);
    if (!p) return E_BAD_REQUEST;
    if (h == 2) return count;                       /* standard error: accepted and dropped */
    if (io->out_n + (size_t)count > io->out_cap) {
        size_t c = io->out_cap ? io->out_cap : 1 << 16;
        while (c < io->out_n + (size_t)count) c *= 2;
        uint8_t *q = realloc(io->out, c);
        if (!q) return E_IO;
        io->out = q; io->out_cap = c;
    }
    memcpy(io->out + io->out_n, p, (size_t)count);
    io->out_n += (size_t)count;
    return count;
}

/* Answer the request the VM is stopped at. Returns 1, answering nothing, when it is a READ to pause at. */
static int answer(TrineVM *vm, MemIO *io)
{
    int64_t k = trine_vm_trap_arg(vm), h = trine_vm_reg(vm, 1), ref = trine_vm_reg(vm, 2), count = trine_vm_reg(vm, 3);
    int64_t r0 = E_UNSUPPORTED;
    if (k == K_READ) {
        uint8_t *p = h == 0 ? buffer(vm, ref, count, 1) : NULL;
        size_t left = io->in_n - io->in_pos;
        if (h != 0) r0 = E_BAD_HANDLE;
        else if (!p) r0 = E_BAD_REQUEST;
        else if (!left && io->pause) return 1;
        else {
            size_t m = left < (size_t)count ? left : (size_t)count;
            memcpy(p, io->in + io->in_pos, m);
            io->in_pos += m;
            r0 = (int64_t)m;
        }
    } else if (k == K_WRITE) {
        r0 = do_write(vm, io, h, ref, count);
    }
    trine_vm_set_reg(vm, 0, r0);
    return 0;
}

int mem_run(TrineVM *vm, const TrineImage *img, MemIO *io, int fresh)
{
    int trap = fresh ? trine_vm_call(vm, trine_image_entry(img), 0) : TRAP_HOST;
    while (trap == TRAP_HOST) {
        if (answer(vm, io)) return TRAP_HOST;
        trap = trine_vm_resume(vm, 0);
    }
    return trap;
}

int prog_open(const uint8_t *tbin, size_t n, int jit, TrineImage **img, TrineJit **j, char *err, size_t errn)
{
    *img = NULL; *j = NULL;
    if (trine_image_load(img, tbin, n, err, errn)) return -1;
    if (jit) *j = trine_jit_build(*img);
    return 0;
}
