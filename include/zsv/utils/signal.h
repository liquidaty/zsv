/*
 * Copyright (C) 2021 Liquidaty and the zsv/lib contributors
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

#ifndef ZSV_SIGNAL_H
#define ZSV_SIGNAL_H

// wasm has no signals: wasi-libc's <signal.h> is a hard #error unless this is
// defined. Set it here so this installed header can be included on wasi without
// the consumer having to know; linking still requires -lwasi-emulated-signal.
#if defined(__wasi__) && !defined(_WASI_EMULATED_SIGNAL)
#define _WASI_EMULATED_SIGNAL
#endif

#include <signal.h>

extern volatile sig_atomic_t zsv_signal_interrupted;

void zsv_handle_ctrl_c_signal(void);

/**
 * ZSV_SIGXFSZ_IGNORE(saved), ZSV_SIGXFSZ_RESTORE(saved): a write that would take a file past the
 * process's file size limit (RLIMIT_FSIZE) raises SIGXFSZ, which by default ends the process. While
 * the signal is ignored, the write fails with EFBIG instead. ZSV_SIGXFSZ_IGNORE() ignores the signal
 * and stores its previous disposition in `saved`, a zsv_sigxfsz_disposition; ZSV_SIGXFSZ_RESTORE()
 * sets that disposition again with signal(), so a handler that was installed with sigaction() loses
 * its flags and mask. Both do nothing on a platform without the signal, and on wasi, where signal()
 * needs the emulation library at link time. The disposition belongs to the whole process: use the
 * pair where no other thread depends on it
 */
#if defined(SIGXFSZ) && !defined(__wasi__)
typedef void (*zsv_sigxfsz_disposition)(int);
#define ZSV_SIGXFSZ_IGNORE(saved) ((saved) = signal(SIGXFSZ, SIG_IGN))
#define ZSV_SIGXFSZ_RESTORE(saved) ((void)((saved) != SIG_ERR && signal(SIGXFSZ, (saved)) == SIG_ERR))
#else
typedef int zsv_sigxfsz_disposition;
#define ZSV_SIGXFSZ_IGNORE(saved) ((saved) = 0)
#define ZSV_SIGXFSZ_RESTORE(saved) ((void)(saved))
#endif

#endif
