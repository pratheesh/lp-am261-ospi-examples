/* Copied unmodified from the author's R5F overlay loader (dload). */
/* dload: minimal loader for ELF32 ARM dynamic objects built by tiarmclang >= 5.1 (-fPIC, --dynamic=lib).
 * Portable C, no malloc, no libc.
 * TI specifics (ch.16.4): DT_HASH/DT_STRTAB/DT_SYMTAB/DT_REL/DT_JMPREL hold FILE OFFSETS, not addresses. */
#ifndef DLOAD_H
#define DLOAD_H
#include <stdint.h>

#define OVD_MAX_SEG 4

enum {
  OVD_OK = 0,
  OVD_E_ARG = -1,        /* null / bad argument */
  OVD_E_TRUNC = -2,      /* a structure lies outside the image buffer */
  OVD_E_ELF = -3,        /* not ELF32 LE ARM ET_DYN/ET_EXEC */
  OVD_E_NOSEG = -4,      /* no PT_LOAD */
  OVD_E_NSEG = -5,       /* more than OVD_MAX_SEG PT_LOAD */
  OVD_E_NODYN = -6,      /* no PT_DYNAMIC or missing DT_SYMTAB/STRTAB/HASH */
  OVD_E_RELOC_TYPE = -7, /* relocation type not emitted by tiarmclang 5.1.1 (see dload.c) */
  OVD_E_RELOC_OFF = -8,  /* relocation offset not inside a loaded segment */
  OVD_E_UNDEF = -9,      /* undefined symbol not found in the export table */
  OVD_E_SYM = -10,       /* symbol index out of range / symbol outside every segment */
  OVD_E_PLACE = -11,     /* destination missing / segment does not fit */
  OVD_E_NOTFOUND = -12   /* ovd_find: no such exported symbol */
};

typedef struct { const char *name; uint32_t addr; } ovd_export; /* base-image export table */
typedef struct { const ovd_export *tab; uint32_t n; } ovd_exports;

typedef struct { uint32_t off, filesz, vaddr, memsz, flags; } ovd_seg;

typedef struct {
  const uint8_t *img; uint32_t len;
  uint32_t nseg; ovd_seg seg[OVD_MAX_SEG];
  uint32_t symoff, nsym, stroff, strsz;      /* .dynsym, .dynstr (file offsets) */
  uint32_t hashoff;                          /* .hash (file offset) */
  uint32_t reloff, relsz, jmpoff, jmpsz;     /* .rel.dyn, .rel.plt (file offsets, 8-byte Elf32_Rel) */
  uint32_t needed_off[2]; uint32_t nneeded;  /* DT_NEEDED name offsets in .dynstr (first 2) */
  uint32_t soname_off;
} ovd_info;

/* Per-segment destination: wr = where the bytes are written now (host pointer; equal to run on target),
 * run = the address the segment will execute / be accessed at. Code and data may be in different memories. */
typedef struct { uint8_t *wr; uint32_t run; } ovd_dest;

typedef struct { uint32_t nreloc, n_abs32, n_rel32; } ovd_stats;

int ovd_open(ovd_info *out, const uint8_t *img, uint32_t len);
/* copy segments, zero .bss, apply .rel.dyn and .rel.plt. dst[i] corresponds to info->seg[i].
 * cap[i] (optional, may be NULL or 0) is the byte capacity of dst[i].wr, checked against seg[i].memsz. */
int ovd_load(const ovd_info *in, const ovd_dest *dst, const uint32_t *cap, const ovd_exports *imp, ovd_stats *st);
/* the two halves of ovd_load, for callers that time copy and relocation separately */
int ovd_copy(const ovd_info *in, const ovd_dest *dst, const uint32_t *cap);
int ovd_reloc(const ovd_info *in, const ovd_dest *dst, const ovd_exports *imp, ovd_stats *st);
/* run address of a defined, exported symbol of the DLL (DT_HASH lookup) */
int ovd_find(const ovd_info *in, const ovd_dest *dst, const char *name, uint32_t *run_addr);
/* enumerate .dynsym of any object (used to build the base-image export table on the host) */
int ovd_sym_at(const ovd_info *in, uint32_t i, const char **name, uint32_t *value, uint32_t *shndx, uint32_t *bind);
const char *ovd_str(const ovd_info *in, uint32_t off);
#endif
