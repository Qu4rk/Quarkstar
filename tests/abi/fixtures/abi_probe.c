/* Synthetic AAPCS32 (softfp) ABI fixtures for the guest<->host bridge.
 *
 * These are original, hand-written C signatures used to derive and verify the
 * calling convention of armv7-apple-ios (Thumb-2, softfp) — the ABI the game
 * binary follows. No game code or data appears here.
 *
 * Compile with:
 *   clang --target=armv7-apple-ios -O1 -S abi_probe.c -o abi_probe.s
 *
 * See tests/abi/check_compiler.py for the automated verification and
 * docs/ADR/ADR-0003-abi-guest-memory-exception-model.md for the conclusions.
 */

typedef struct { int a, b; } S8;             /* 8-byte composite            */
typedef struct { int a, b, c, d; } S16;      /* 16-byte composite           */
typedef struct { int a, b, c, d, e; } S20;   /* 20-byte composite (split)   */
typedef struct { int a, b, c, d, e, f, g, h; } S32; /* 32-byte composite    */
typedef struct { char c; long long ll; char d; } CLD; /* 8-aligned composite */
typedef struct { int a; double d; int b; } Mixed;     /* 24-byte, align 8   */
typedef struct { double a, b; } D16;         /* 16-byte, two doubles        */

/* Fixed integer args: a@r0, b@r1. */
int add_two(int a, int b) { return a + b; }

/* 64-bit fundamental alignment: a@r0, b@r2:r3 (r1 skipped), c on the stack. */
long long combine64(int a, long long b, int c) { return (long long)a + b + c; }

/* softfp: doubles travel in core registers r0:r1 / r2:r3. */
double hfa_probe(double a, double b) { return a + b; }

/* softfp: floats travel in core registers r0 / r1. */
float add_f(float a, float b) { return a + b; }

/* Composite return sizes: S1/S4 -> r0, S8/S16 -> sret (hidden pointer in r0). */
typedef struct { char c; } S1;
typedef struct { int x; } S4;
S1 ret_s1(int v) { S1 s = { (char)v }; return s; }
S4 ret_s4(int v) { S4 s = { v }; return s; }
S8 ret_s8(int v) { S8 s = { v, v + 1 }; return s; }
S16 ret_s16(int v) { S16 s = { v, v + 1, v + 2, v + 3 }; return s; }

/* 8-byte composite of a single 64-bit member still returns via sret. */
typedef struct { double d; } D8;
typedef struct { long long ll; } L8;
D8 ret_d8(double x) { D8 s = { x }; return s; }
L8 ret_l8(long long x) { L8 s = { x }; return s; }

/* Composite ARG passing: tight-packed to 4-byte words, no even alignment. */
long long take_cld(CLD s) { return s.ll; }
double sum_mixed(Mixed m) { return (double)m.a + m.d + (double)m.b; }

/* Composite align-8 as a non-first argument stays tight-packed at r1. */
extern long long f1(int x, Mixed m, int y);
long long g1(int x, Mixed m, int y) { return f1(x, m, y); }

/* sret shifts real arguments right; top-level 64-bit arg keeps even alignment. */
CLD make_cld(char c, long long ll, char d) { CLD s = { c, ll, d }; return s; }

/* Variadic: named args in r0-r3, anonymous args via a register-save area. */
typedef __builtin_va_list va_list;
int var_read_int(int fixed, ...);
