#pragma once
#include <stdint.h>
#include <stddef.h>
typedef struct { const char *name; const char *lib; int is_data; } TLImport;
typedef struct { uint32_t addr; uint32_t imp; } TLStub;
typedef struct { uint32_t addr; int32_t imp; int32_t addend; int pcrel; } TLPtrFix;  /* imp -1: addend is the final value */
extern const TLImport tl_imports[]; extern const size_t tl_nimports;
extern const TLStub tl_stubs[]; extern const size_t tl_nstubs;
extern const TLPtrFix tl_ptrfix[]; extern const size_t tl_nptrfix;
extern const TLStub tl_localstubs[]; extern const size_t tl_nlocalstubs;  /* .imp holds target address */
typedef struct { const char *module; const char *name; uint32_t addr; } TLModExport;
extern const TLModExport tl_modexports[]; extern const size_t tl_nmodexports;
extern const uint32_t tl_initfuncs[]; extern const size_t tl_ninitfuncs;

#define FAKE_FN_BASE   0xE0000000u   /* import i's function lives at FAKE_FN_BASE + 16*i */
#define FAKE_DATA_BASE 0xC0000000u   /* import i's data block at FAKE_DATA_BASE + 4096*i */
#define FAKE_VT_BASE   0xE8000000u   /* vtable slot calls: FAKE_VT_BASE + (i<<10) + 4*slot */
