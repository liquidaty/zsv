/*
 * Copyright (C) 2021 Tai Chi Minh Ralph Eastwood
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

#ifndef ZSV_UTILS_COMPILER
#define ZSV_UTILS_COMPILER

#ifdef HAVE___BUILTIN_EXPECT

#ifndef LIKELY
#define LIKELY(x) __builtin_expect(!!(x), 1)
#endif

#ifndef UNLIKELY
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#endif

#ifndef VERY_LIKELY
#ifdef NO___BUILTIN_EXPECT_WITH_PROBABILITY
#define VERY_LIKELY(x) LIKELY(x)
#else
#define VERY_LIKELY(x) __builtin_expect_with_probability(!!(x), 1, 0.999)
#endif
#endif

#ifndef VERY_UNLIKELY
#ifdef NO___BUILTIN_EXPECT_WITH_PROBABILITY
#define VERY_UNLIKELY(x) UNLIKELY(x)
#else
#define VERY_UNLIKELY(x) __builtin_expect_with_probability(!!(x), 0, 0.999)
#endif
#endif

#else
/* no HAVE___BUILTIN_EXPECT */
#ifndef LIKELY
#define LIKELY(x) (!!(x))
#endif

#ifndef UNLIKELY
#define UNLIKELY(x) (!!(x))
#endif

#ifndef VERY_LIKELY
#define VERY_LIKELY(x) (!!(x))
#endif

#ifndef VERY_UNLIKELY
#define VERY_UNLIKELY(x) (!!(x))
#endif

#endif /* HAVE___BUILTIN_EXPECT */

/* Warn (and, under -Werror, fail to compile) when a function's return value is ignored by a caller. */
#ifndef ZSV_WARN_UNUSED_RESULT
#if defined(__GNUC__) || defined(__clang__)
#define ZSV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#elif defined(_MSC_VER)
#define ZSV_WARN_UNUSED_RESULT _Check_return_
#else
#define ZSV_WARN_UNUSED_RESULT
#endif
#endif

/* Keep a rarely-run function out of line and out of the hot code layout. */
#ifndef ZSV_NOINLINE
#if defined(__GNUC__) || defined(__clang__)
#define ZSV_NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER)
#define ZSV_NOINLINE __declspec(noinline)
#else
#define ZSV_NOINLINE
#endif
#endif

#ifndef ZSV_COLD
#if defined(__GNUC__) || defined(__clang__)
#define ZSV_COLD __attribute__((cold))
#else
#define ZSV_COLD
#endif
#endif

/* Inline a function at every call site, whatever the optimizer's size heuristics decide; use after `static` */
#ifndef ZSV_ALWAYS_INLINE
#if defined(__GNUC__) || defined(__clang__)
#define ZSV_ALWAYS_INLINE __attribute__((always_inline)) inline
#elif defined(_MSC_VER)
#define ZSV_ALWAYS_INLINE __forceinline
#else
#define ZSV_ALWAYS_INLINE inline
#endif
#endif

/* Check a printf-style call's arguments against its format: fmt_idx is the format's 1-based
 * parameter position, arg_idx that of the first variadic argument */
#ifndef ZSV_PRINTF_FORMAT
#if defined(__GNUC__) || defined(__clang__)
#define ZSV_PRINTF_FORMAT(fmt_idx, arg_idx) __attribute__((format(printf, fmt_idx, arg_idx)))
#else
#define ZSV_PRINTF_FORMAT(fmt_idx, arg_idx)
#endif
#endif

#endif /* ZSV_UTILS_COMPILER */
