/* Copied unmodified from the author's R5F overlay loader (dload). Portable C, no malloc, no libc. */
#include "dload.h"

#define PT_LOAD 1
#define PT_DYNAMIC 2
#define DT_NULL 0
#define DT_NEEDED 1
#define DT_PLTRELSZ 2
#define DT_HASH 4
#define DT_STRTAB 5
#define DT_SYMTAB 6
#define DT_STRSZ 10
#define DT_SONAME 14
#define DT_REL 17
#define DT_RELSZ 18
#define DT_JMPREL 23
#define SHN_UNDEF 0
#define SHN_ABS 0xfff1
/* The only dynamic relocation types seen in tiarmclang 5.1.1 output (tiarmreadelf -r over every DLL built for
 * this item, ARM and Thumb, .rel.dyn and .rel.plt): see the dload design notes (not included). */
#define R_ARM_ABS32 2
#define R_ARM_REL32 3

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | (rd16(p + 2) << 16); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static int in_img(const ovd_info *in, uint32_t off, uint32_t n) { return off <= in->len && n <= in->len - off; }

int ovd_open(ovd_info *o, const uint8_t *img, uint32_t len) {
  uint32_t i, phoff, phnum, dynoff = 0, dynsz = 0;
  uint32_t hashoff = 0, symoff = 0, stroff = 0, jmpsz = 0;
  if (!o || !img) return OVD_E_ARG;
  o->img = img; o->len = len; o->nseg = 0; o->nneeded = 0; o->soname_off = 0;
  o->reloff = o->relsz = o->jmpoff = o->jmpsz = o->strsz = 0;
  if (len < 52) return OVD_E_TRUNC;
  if (img[0] != 0x7f || img[1] != 'E' || img[2] != 'L' || img[3] != 'F' || img[4] != 1 || img[5] != 1) return OVD_E_ELF;
  if ((rd16(img + 16) != 3 /* ET_DYN */ && rd16(img + 16) != 2 /* ET_EXEC, --dynamic=exe */) || rd16(img + 18) != 40 /* EM_ARM */) return OVD_E_ELF;
  phoff = rd32(img + 28); phnum = rd16(img + 44);
  if (rd16(img + 42) != 32 || !in_img(o, phoff, phnum * 32)) return OVD_E_TRUNC;
  for (i = 0; i < phnum; i++) {
    const uint8_t *ph = img + phoff + i * 32;
    uint32_t t = rd32(ph);
    if (t == PT_LOAD) {
      ovd_seg *s;
      if (o->nseg == OVD_MAX_SEG) return OVD_E_NSEG;
      s = &o->seg[o->nseg++];
      s->off = rd32(ph + 4); s->vaddr = rd32(ph + 8); s->filesz = rd32(ph + 16); s->memsz = rd32(ph + 20); s->flags = rd32(ph + 24);
      if (s->filesz > s->memsz || !in_img(o, s->off, s->filesz)) return OVD_E_TRUNC;
    } else if (t == PT_DYNAMIC) { dynoff = rd32(ph + 4); dynsz = rd32(ph + 16); }
  }
  if (!o->nseg) return OVD_E_NOSEG;
  if (!dynsz || !in_img(o, dynoff, dynsz)) return OVD_E_NODYN;
  for (i = 0; i + 8 <= dynsz; i += 8) {
    uint32_t tag = rd32(img + dynoff + i), val = rd32(img + dynoff + i + 4);
    if (tag == DT_NULL) break;
    switch (tag) {
      case DT_NEEDED: if (o->nneeded < 2) o->needed_off[o->nneeded] = val; o->nneeded++; break;
      case DT_PLTRELSZ: jmpsz = val; break;
      case DT_HASH: hashoff = val; break;
      case DT_STRTAB: stroff = val; break;
      case DT_SYMTAB: symoff = val; break;
      case DT_STRSZ: o->strsz = val; break;
      case DT_SONAME: o->soname_off = val; break;
      case DT_REL: o->reloff = val; break;
      case DT_RELSZ: o->relsz = val; break;
      case DT_JMPREL: o->jmpoff = val; break;
      default: break;
    }
  }
  if (!hashoff || !stroff || !symoff) return OVD_E_NODYN;
  if (!in_img(o, hashoff, 8)) return OVD_E_TRUNC;
  o->hashoff = hashoff; o->symoff = symoff; o->stroff = stroff;
  o->nsym = rd32(img + hashoff + 4);                      /* nchain == number of symbols */
  o->jmpsz = jmpsz;
  if (!in_img(o, symoff, o->nsym * 16) || !in_img(o, stroff, o->strsz)) return OVD_E_TRUNC;
  if (!in_img(o, hashoff, 8 + 4 * (rd32(img + hashoff) + o->nsym))) return OVD_E_TRUNC;
  if (o->relsz && !in_img(o, o->reloff, o->relsz)) return OVD_E_TRUNC;
  if (o->jmpsz && !in_img(o, o->jmpoff, o->jmpsz)) return OVD_E_TRUNC;
  return OVD_OK;
}

const char *ovd_str(const ovd_info *in, uint32_t off) { return off < in->strsz ? (const char *)in->img + in->stroff + off : ""; }

int ovd_sym_at(const ovd_info *in, uint32_t i, const char **name, uint32_t *value, uint32_t *shndx, uint32_t *bind) {
  const uint8_t *s;
  if (i >= in->nsym) return OVD_E_SYM;
  s = in->img + in->symoff + i * 16;
  if (name) *name = ovd_str(in, rd32(s));
  if (value) *value = rd32(s + 4);
  if (shndx) *shndx = rd16(s + 14);
  if (bind) *bind = s[12] >> 4;
  return OVD_OK;
}

static int streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

static uint32_t elf_hash(const char *n) {
  uint32_t h = 0, g;
  while (*n) { h = (h << 4) + (uint8_t)*n++; g = h & 0xf0000000u; if (g) h ^= g >> 24; h &= ~g; }
  return h;
}

/* index of the PT_LOAD holding link-time address a; -1 if none */
static int seg_of(const ovd_info *in, uint32_t a) {
  uint32_t i;
  for (i = 0; i < in->nseg; i++) if (a >= in->seg[i].vaddr && a - in->seg[i].vaddr < in->seg[i].memsz) return (int)i;
  return -1;
}

int ovd_find(const ovd_info *in, const ovd_dest *dst, const char *name, uint32_t *run) {
  const uint8_t *h = in->img + in->hashoff;
  uint32_t nb = rd32(h), idx, guard = 0;
  if (!nb) return OVD_E_NOTFOUND;
  idx = rd32(h + 8 + 4 * (elf_hash(name) % nb));
  while (idx && idx < in->nsym && guard++ <= in->nsym) {
    const char *n; uint32_t v, sh, b; int sg;
    ovd_sym_at(in, idx, &n, &v, &sh, &b);
    if (sh != SHN_UNDEF && streq(n, name)) {
      sg = seg_of(in, v & ~1u);
      if (sg < 0) return OVD_E_SYM;
      *run = v - in->seg[sg].vaddr + dst[sg].run;
      return OVD_OK;
    }
    idx = rd32(h + 8 + 4 * nb + 4 * idx);                 /* chain[idx] */
  }
  return OVD_E_NOTFOUND;
}

/* S for the symbol of a relocation */
static int sym_value(const ovd_info *in, const ovd_dest *dst, const ovd_exports *imp, uint32_t si, uint32_t *S) {
  const char *n; uint32_t v, sh, b, k;
  int r = ovd_sym_at(in, si, &n, &v, &sh, &b), sg;
  if (r) return r;
  if (sh == SHN_UNDEF) {
    if (!imp) return OVD_E_UNDEF;
    for (k = 0; k < imp->n; k++) if (streq(imp->tab[k].name, n)) { *S = imp->tab[k].addr; return OVD_OK; }
    return OVD_E_UNDEF;
  }
  if (sh == SHN_ABS) { *S = v; return OVD_OK; }
  sg = seg_of(in, v & ~1u);
  if (sg < 0) return OVD_E_SYM;
  *S = v - in->seg[sg].vaddr + dst[sg].run;               /* keeps the Thumb bit of v */
  return OVD_OK;
}

static int apply(const ovd_info *in, const ovd_dest *dst, const ovd_exports *imp, uint32_t off, uint32_t n, ovd_stats *st) {
  uint32_t i;
  for (i = 0; i + 8 <= n; i += 8) {
    const uint8_t *r = in->img + off + i;
    uint32_t P = rd32(r), info = rd32(r + 4), type = info & 0xff, si = info >> 8, S, A, V;
    int sg = seg_of(in, P), e;
    uint8_t *w;
    if (sg < 0 || in->seg[sg].memsz - (P - in->seg[sg].vaddr) < 4) return OVD_E_RELOC_OFF;
    if (type != R_ARM_ABS32 && type != R_ARM_REL32) return OVD_E_RELOC_TYPE;
    e = sym_value(in, dst, imp, si, &S);
    if (e) return e;
    w = dst[sg].wr + (P - in->seg[sg].vaddr);
    A = rd32(w);                                          /* REL: implicit addend in the place */
    if (type == R_ARM_ABS32) { V = S + A; if (st) st->n_abs32++; }
    else { V = S + A - (dst[sg].run + (P - in->seg[sg].vaddr)); if (st) st->n_rel32++; }
    wr32(w, V);
    if (st) st->nreloc++;
  }
  return OVD_OK;
}

/* step 1 of 2: copy the segments to their destinations (word copy when both ends are 4-byte aligned) and zero .bss. Separate from ovd_reloc so a caller can time them apart. */
int ovd_copy(const ovd_info *in, const ovd_dest *dst, const uint32_t *cap) {
  uint32_t i, k;
  if (!in || !dst) return OVD_E_ARG;
  for (i = 0; i < in->nseg; i++) {
    const ovd_seg *s = &in->seg[i];
    const uint8_t *src = in->img + s->off;
    uint8_t *w = dst[i].wr;
    if (!w) return OVD_E_PLACE;
    if (cap && cap[i] && s->memsz > cap[i]) return OVD_E_PLACE;
    k = 0;
    if ((((uintptr_t)w | (uintptr_t)src) & 3u) == 0) {
      for (; k + 4 <= s->filesz; k += 4) *(volatile uint32_t *)(w + k) = *(const uint32_t *)(src + k);
    }
    for (; k < s->filesz; k++) w[k] = src[k];
    for (; k < s->memsz; k++) w[k] = 0;
  }
  return OVD_OK;
}

/* step 2 of 2: apply .rel.dyn (and .rel.plt if outside) to the already copied destination */
int ovd_reloc(const ovd_info *in, const ovd_dest *dst, const ovd_exports *imp, ovd_stats *st) {
  int e;
  if (!in || !dst) return OVD_E_ARG;
  if (st) st->nreloc = st->n_abs32 = st->n_rel32 = 0;
  e = apply(in, dst, imp, in->reloff, in->relsz, st);
  if (e) return e;
  /* tiarmclang 5.1.1: DT_RELSZ already COVERS the .rel.plt entries (RELSZ 104 = .rel.dyn 88 + .rel.plt 16); applying
   * DT_JMPREL again would add S twice (ABS32 re-reads its own result as the addend). Only walk it if it lies outside. */
  if (in->jmpsz && !(in->jmpoff >= in->reloff && in->jmpoff - in->reloff < in->relsz))
    e = apply(in, dst, imp, in->jmpoff, in->jmpsz, st);
  return e;
}

int ovd_load(const ovd_info *in, const ovd_dest *dst, const uint32_t *cap, const ovd_exports *imp, ovd_stats *st) {
  int e = ovd_copy(in, dst, cap);
  if (e) return e;
  return ovd_reloc(in, dst, imp, st);
}
