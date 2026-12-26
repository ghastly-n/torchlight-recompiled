#pragma once
#include <stdint.h>
#include <string.h>
/* On Linux the game's 4 GB of memory is always mapped at this address (main.c), so compiled code can use it
   as a constant. Through a pointer variable it had to be loaded again after nearly every write. Elsewhere
   (macOS keeps that range for itself) it stays a variable. */
#if defined(__linux__) && !defined(TL_MEM_VARIABLE)
#define TL_MEM_BASE 0x1000000000ull
#define MEM ((uint8_t *)TL_MEM_BASE)
#else
extern uint8_t *MEM;
#endif
extern uint8_t CPU[0x10000];
typedef void (*BridgeFn)(void);

static inline uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, MEM + a, 4); return v; }
static inline void wr32(uint32_t a, uint32_t v) { memcpy(MEM + a, &v, 4); }
static inline uint32_t ESP(void) { uint32_t v; memcpy(&v, CPU + 0x10, 4); return v; }
static inline void set_ESP(uint32_t v) { memcpy(CPU + 0x10, &v, 4); }
/* i386 cdecl: at entry [ESP] = return address, arguments from [ESP+4] */
static inline uint32_t ARG(int i) { return rd32(ESP() + 4 + 4 * i); }
static inline float ARGF(int i) { float f; memcpy(&f, MEM + ESP() + 4 + 4 * i, 4); return f; }
static inline double ARGD(int i) { double d; memcpy(&d, MEM + ESP() + 4 + 4 * i, 8); return d; }
static inline void RET(uint32_t v) { memcpy(CPU + 0x0, &v, 4); }
static inline void RET64(uint64_t v) { uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32); memcpy(CPU, &lo, 4); memcpy(CPU + 8, &hi, 4); }
/* floats/doubles come back in x87 ST0; the recompiler stores ST0 as a C double */
static inline void RETF(double d) { memcpy(CPU + 0x1100, &d, 8); memset(CPU + 0x1108, 0, 2); }
static inline char *P(uint32_t a) { return (char *)(MEM + a); }

BridgeFn bridge_lookup(const char *name);
void bridge_init_data(void);
uint32_t tl_import_addr(uint32_t i);
void tl_report(void);
uint32_t g_malloc(uint32_t n); void g_free(uint32_t p); uint32_t g_size(uint32_t p);
extern int tl_trace;
uint32_t tl_cb_addr(BridgeFn fn, const char *name);
uint32_t tl_make_string(uint32_t src, uint32_t n, int cs);
uint32_t tl_string_data(uint32_t obj);
uint32_t tl_string_len(uint32_t obj);
