/* Quarkstar guest Objective-C metadata registry implementation. */
#include "qs_objc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int objc_read32(QsGuestMemory *mem, uint32_t addr, uint32_t *out) {
    return qs_mem_read32(mem, addr, out) == QS_OK;
}

static int objc_read_cstr(QsGuestMemory *mem, uint32_t addr, char *out,
                          size_t cap) {
    size_t i;
    if (out == NULL || cap == 0u) {
        return 0;
    }
    out[0] = '\0';
    if (addr == 0u) {
        return 0;
    }
    for (i = 0; i + 1u < cap; i++) {
        uint32_t b = 0;
        if (qs_mem_read8(mem, addr + (uint32_t)i, &b) != QS_OK) {
            out[0] = '\0';
            return 0;
        }
        out[i] = (char)(b & 0xFFu);
        if (out[i] == '\0') {
            return 1;
        }
    }
    out[cap - 1u] = '\0';
    return 1;
}

static const QsSectionInfo *objc_section(const QsLoadedImage *img,
                                         const char *sectname) {
    uint32_t i;
    if (img == NULL) {
        return NULL;
    }
    for (i = 0; i < img->section_count; i++) {
        if (strcmp(img->sections[i].sectname, sectname) == 0) {
            return &img->sections[i];
        }
    }
    return NULL;
}

static int objc_name_at_class(QsGuestMemory *mem, uint32_t class_va,
                              char *out, size_t cap) {
    uint32_t ro = 0, name_ptr = 0;
    if (!objc_read32(mem, class_va + 16u, &ro) || ro == 0u) {
        return 0;
    }
    if (!objc_read32(mem, ro + 16u, &name_ptr)) {
        return 0;
    }
    return objc_read_cstr(mem, name_ptr, out, cap);
}

static int objc_bind_class_name(const QsLoadedImage *img, uint32_t addr,
                                char *out, size_t cap) {
    static const char prefix[] = "_OBJC_CLASS_$_";
    uint32_t i;
    if (img == NULL || out == NULL || cap == 0u) {
        return 0;
    }
    out[0] = '\0';
    for (i = 0; i < img->bind_count; i++) {
        const char *sym;
        size_t n;
        if (img->binds[i].address != addr) {
            continue;
        }
        sym = qs_dyld_string(img, img->binds[i].name_off);
        if (sym == NULL || strncmp(sym, prefix, sizeof prefix - 1u) != 0) {
            continue;
        }
        sym += sizeof prefix - 1u;
        n = strlen(sym);
        if (n + 1u > cap) {
            n = cap - 1u;
        }
        memcpy(out, sym, n);
        out[n] = '\0';
        return out[0] != '\0';
    }
    return 0;
}

static int objc_ensure_class_cap(QsObjcRegistry *reg) {
    uint32_t cap;
    QsObjcClass *p;
    if (reg->class_count < reg->class_cap) {
        return QS_OK;
    }
    cap = reg->class_cap == 0u ? 32u : reg->class_cap * 2u;
    if (cap < reg->class_cap) {
        return QS_ERR_TOO_MANY;
    }
    p = (QsObjcClass *)realloc(reg->classes, (size_t)cap * sizeof *p);
    if (p == NULL) {
        return QS_ERR_NOMEM;
    }
    reg->classes = p;
    reg->class_cap = cap;
    return QS_OK;
}

static int objc_add_class(QsObjcRegistry *reg, const char *name, int is_host,
                          uint32_t class_va, uint32_t meta_va) {
    QsObjcClass *cls;
    int st;
    if (reg->class_count >= 20000u) {
        snprintf(reg->error, sizeof reg->error, "too many ObjC classes");
        return -1;
    }
    st = objc_ensure_class_cap(reg);
    if (st != QS_OK) {
        snprintf(reg->error, sizeof reg->error, "out of memory for ObjC classes");
        return -1;
    }
    cls = &reg->classes[reg->class_count];
    memset(cls, 0, sizeof *cls);
    snprintf(cls->name, sizeof cls->name, "%s", name != NULL ? name : "");
    cls->is_host = is_host;
    cls->class_va = class_va;
    cls->meta_va = meta_va;
    cls->super_index = -1;
    return (int)reg->class_count++;
}

int qs_objc_find_class_by_name(const QsObjcRegistry *reg, const char *name) {
    uint32_t i;
    if (reg == NULL || name == NULL || name[0] == '\0') {
        return -1;
    }
    for (i = 0; i < reg->class_count; i++) {
        if (strcmp(reg->classes[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int qs_objc_find_class_by_va(const QsObjcRegistry *reg, uint32_t va) {
    uint32_t i;
    if (reg == NULL || va == 0u) {
        return -1;
    }
    for (i = 0; i < reg->class_count; i++) {
        if (reg->classes[i].class_va == va) {
            return (int)i;
        }
    }
    for (i = 0; i < reg->class_count; i++) {
        if (reg->classes[i].meta_va == va) {
            return (int)i;
        }
    }
    return -1;
}

QsObjcClass *qs_objc_class_at(QsObjcRegistry *reg, uint32_t index) {
    if (reg == NULL || index >= reg->class_count) {
        return NULL;
    }
    return &reg->classes[index];
}

static QsObjcClass *objc_find_or_add_host(QsObjcRegistry *reg,
                                          const char *name) {
    int idx = qs_objc_find_class_by_name(reg, name);
    if (idx >= 0) {
        return &reg->classes[idx];
    }
    idx = objc_add_class(reg, name, 1, 0u, 0u);
    if (idx < 0) {
        return NULL;
    }
    return &reg->classes[idx];
}

static int objc_add_method(QsObjcMethod **arr, uint32_t *count,
                           uint32_t *cap, const char *selector, uint32_t imp) {
    QsObjcMethod *p;
    uint32_t i;
    for (i = 0; i < *count; i++) {
        if (strcmp((*arr)[i].selector, selector) == 0) {
            (*arr)[i].imp = imp;
            return QS_OK;
        }
    }
    if (*count >= 20000u) {
        return QS_ERR_TOO_MANY;
    }
    if (*count == *cap) {
        uint32_t ncap = *cap == 0u ? 16u : *cap * 2u;
        if (ncap < *cap) {
            return QS_ERR_TOO_MANY;
        }
        p = (QsObjcMethod *)realloc(*arr, (size_t)ncap * sizeof *p);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        *arr = p;
        *cap = ncap;
    }
    memset(&(*arr)[*count], 0, sizeof (*arr)[*count]);
    snprintf((*arr)[*count].selector, QS_OBJC_MAX_SELECTOR, "%s", selector);
    (*arr)[*count].imp = imp;
    (*count)++;
    return QS_OK;
}

static int objc_merge_method_list(QsGuestMemory *mem, uint32_t list_va,
                                  QsObjcMethod **arr, uint32_t *count,
                                  uint32_t *cap) {
    uint32_t flags = 0, method_count = 0, entsize, i;
    if (list_va == 0u) {
        return QS_OK;
    }
    if (!objc_read32(mem, list_va, &flags) ||
        !objc_read32(mem, list_va + 4u, &method_count)) {
        return QS_OK;
    }
    entsize = flags & ~3u;
    if (entsize < 12u || entsize > 64u || method_count > 20000u) {
        return QS_OK;
    }
    if ((uint64_t)list_va + 8u + (uint64_t)method_count * entsize >
        0x100000000ULL) {
        return QS_OK;
    }
    for (i = 0; i < method_count; i++) {
        uint32_t base = list_va + 8u + i * entsize;
        uint32_t sel_ptr = 0, imp = 0;
        char selector[QS_OBJC_MAX_SELECTOR];
        if (!objc_read32(mem, base, &sel_ptr) ||
            !objc_read32(mem, base + 8u, &imp)) {
            continue;
        }
        if (imp == 0u) {
            continue;
        }
        if (!objc_read_cstr(mem, sel_ptr, selector, sizeof selector) ||
            selector[0] == '\0') {
            continue;
        }
        if (objc_add_method(arr, count, cap, selector, imp) != QS_OK) {
            return QS_ERR_NOMEM;
        }
    }
    return QS_OK;
}

static int objc_parse_class(QsObjcRegistry *reg, QsGuestMemory *mem,
                            const QsLoadedImage *img, uint32_t class_va) {
    uint32_t isa = 0, super_va = 0, ro = 0, meta_ro = 0;
    uint32_t name_ptr = 0, inst_size = 0, inst_methods = 0, cls_methods = 0;
    char name[QS_OBJC_MAX_NAME];
    char super_name[QS_OBJC_MAX_NAME];
    int idx;

    if (class_va == 0u) {
        return QS_OK;
    }
    if (!objc_read32(mem, class_va, &isa) ||
        !objc_read32(mem, class_va + 4u, &super_va) ||
        !objc_read32(mem, class_va + 16u, &ro) || ro == 0u) {
        return QS_OK;
    }
    if (!objc_read32(mem, ro + 16u, &name_ptr) ||
        !objc_read_cstr(mem, name_ptr, name, sizeof name) || name[0] == '\0') {
        return QS_OK;
    }
    if (qs_objc_find_class_by_va(reg, class_va) >= 0) {
        return QS_OK;
    }
    super_name[0] = '\0';
    if (super_va != 0u) {
        if (!objc_name_at_class(mem, super_va, super_name, sizeof super_name)) {
            super_name[0] = '\0';
        }
    }
    if (super_name[0] == '\0') {
        (void)objc_bind_class_name(img, class_va + 4u, super_name,
                                   sizeof super_name);
    }
    if (!objc_read32(mem, ro + 8u, &inst_size)) {
        inst_size = 0u;
    }
    if (!objc_read32(mem, ro + 20u, &inst_methods)) {
        inst_methods = 0u;
    }
    if (isa != 0u && objc_read32(mem, isa + 16u, &meta_ro) && meta_ro != 0u) {
        if (!objc_read32(mem, meta_ro + 20u, &cls_methods)) {
            cls_methods = 0u;
        }
    }
    idx = objc_add_class(reg, name, 0, class_va, isa);
    if (idx < 0) {
        return QS_ERR_NOMEM;
    }
    reg->classes[idx].ro_va = ro;
    reg->classes[idx].superclass_va = super_va;
    reg->classes[idx].instance_size = inst_size;
    snprintf(reg->classes[idx].super_name, sizeof reg->classes[idx].super_name,
             "%s", super_name);
    (void)objc_merge_method_list(mem, inst_methods,
                                 &reg->classes[idx].methods,
                                 &reg->classes[idx].method_count,
                                 &reg->classes[idx].method_cap);
    (void)objc_merge_method_list(mem, cls_methods,
                                 &reg->classes[idx].class_methods,
                                 &reg->classes[idx].class_method_count,
                                 &reg->classes[idx].class_method_cap);
    return QS_OK;
}

static void objc_parse_classlist(QsObjcRegistry *reg, QsGuestMemory *mem,
                                 const QsLoadedImage *img) {
    const QsSectionInfo *sec = objc_section(img, "__objc_classlist");
    uint32_t count, i;
    if (sec == NULL || sec->size < 4u) {
        return;
    }
    count = sec->size / 4u;
    if (count > 20000u) {
        count = 20000u;
    }
    for (i = 0; i < count; i++) {
        uint32_t ptr = 0;
        if (!objc_read32(mem, sec->addr + i * 4u, &ptr)) {
            continue;
        }
        (void)objc_parse_class(reg, mem, img, ptr);
    }
}

static void objc_parse_categories(QsObjcRegistry *reg, QsGuestMemory *mem,
                                  const QsLoadedImage *img) {
    const QsSectionInfo *sec = objc_section(img, "__objc_catlist");
    uint32_t count, i;
    if (sec == NULL || sec->size < 4u) {
        return;
    }
    count = sec->size / 4u;
    if (count > 20000u) {
        count = 20000u;
    }
    for (i = 0; i < count; i++) {
        uint32_t cat_va = 0, cls_va = 0, inst_methods = 0, cls_methods = 0;
        char cls_name[QS_OBJC_MAX_NAME];
        int idx = -1;
        if (!objc_read32(mem, sec->addr + i * 4u, &cat_va) || cat_va == 0u) {
            continue;
        }
        reg->category_count++;
        if (!objc_read32(mem, cat_va + 4u, &cls_va)) {
            continue;
        }
        if (!objc_read32(mem, cat_va + 8u, &inst_methods)) {
            inst_methods = 0u;
        }
        if (!objc_read32(mem, cat_va + 12u, &cls_methods)) {
            cls_methods = 0u;
        }
        if (cls_va != 0u) {
            idx = qs_objc_find_class_by_va(reg, cls_va);
        }
        if (idx < 0) {
            cls_name[0] = '\0';
            if (objc_bind_class_name(img, cat_va + 4u, cls_name,
                                     sizeof cls_name)) {
                idx = qs_objc_find_class_by_name(reg, cls_name);
            }
        }
        if (idx < 0 && cls_va != 0u) {
            if (objc_name_at_class(mem, cls_va, cls_name, sizeof cls_name)) {
                idx = qs_objc_find_class_by_name(reg, cls_name);
            }
        }
        if (idx < 0 && cls_name[0] != 0) {
            /* Category on an external/host class (e.g. NSString): create the
             * host placeholder now and merge its guest IMPs so msgSend can
             * dispatch them when the host class is created later. */
            if (objc_find_or_add_host(reg, cls_name) != NULL) {
                idx = qs_objc_find_class_by_name(reg, cls_name);
            }
        }
        if (idx < 0) {
            continue;
        }
        (void)objc_merge_method_list(mem, inst_methods,
                                     &reg->classes[idx].methods,
                                     &reg->classes[idx].method_count,
                                     &reg->classes[idx].method_cap);
        (void)objc_merge_method_list(mem, cls_methods,
                                     &reg->classes[idx].class_methods,
                                     &reg->classes[idx].class_method_count,
                                     &reg->classes[idx].class_method_cap);
    }
}

static void objc_link_superclasses(QsObjcRegistry *reg) {
    uint32_t i;
    for (i = 0; i < reg->class_count; i++) {
        uint32_t super_va;
        char super_name[QS_OBJC_MAX_NAME];
        int target;
        super_va = reg->classes[i].superclass_va;
        memcpy(super_name, reg->classes[i].super_name, sizeof super_name);
        target = -1;
        if (super_va != 0u) {
            uint32_t j;
            for (j = 0; j < reg->class_count; j++) {
                if (reg->classes[j].class_va == super_va) {
                    target = (int)j;
                    break;
                }
            }
        }
        if (target < 0 && super_name[0] != '\0') {
            target = qs_objc_find_class_by_name(reg, super_name);
            if (target < 0) {
                (void)objc_find_or_add_host(reg, super_name);
                target = qs_objc_find_class_by_name(reg, super_name);
            }
        }
        if (target >= 0 && (uint32_t)target != i) {
            reg->classes[i].super_index = target;
        }
    }
}

int qs_objc_parse(QsObjcRegistry *reg, QsGuestMemory *mem,
                  const QsLoadedImage *img) {
    const QsSectionInfo *sec;
    if (reg == NULL || mem == NULL || img == NULL) {
        return QS_ERR_ARG;
    }
    memset(reg, 0, sizeof *reg);
    reg->mem = mem;
    objc_parse_classlist(reg, mem, img);
    objc_parse_categories(reg, mem, img);
    objc_link_superclasses(reg);
    sec = objc_section(img, "__objc_protolist");
    reg->protocol_count = sec != NULL ? sec->size / 4u : 0u;
    sec = objc_section(img, "__objc_selrefs");
    reg->selref_count = sec != NULL ? sec->size / 4u : 0u;
    sec = objc_section(img, "__objc_classrefs");
    reg->classref_count = sec != NULL ? sec->size / 4u : 0u;
    return QS_OK;
}

void qs_objc_destroy(QsObjcRegistry *reg) {
    uint32_t i;
    if (reg == NULL) {
        return;
    }
    for (i = 0; i < reg->class_count; i++) {
        free(reg->classes[i].methods);
        free(reg->classes[i].class_methods);
    }
    free(reg->classes);
    memset(reg, 0, sizeof *reg);
}

uint32_t qs_objc_lookup_method_from_index(const QsObjcRegistry *reg, int idx,
                                          const char *selector,
                                          int class_method) {
    uint32_t depth = 0;
    if (reg == NULL || selector == NULL || selector[0] == '\0') {
        return 0u;
    }
    while (idx >= 0 && (uint32_t)idx < reg->class_count && depth++ < 256u) {
        const QsObjcClass *cls = &reg->classes[idx];
        const QsObjcMethod *arr = class_method ? cls->class_methods : cls->methods;
        uint32_t n = class_method ? cls->class_method_count : cls->method_count;
        uint32_t i;
        for (i = 0; i < n; i++) {
            if (strcmp(arr[i].selector, selector) == 0) {
                return arr[i].imp;
            }
        }
        idx = cls->super_index;
    }
    return 0u;
}

uint32_t qs_objc_lookup_method(const QsObjcRegistry *reg, uint32_t class_va,
                               const char *selector, int class_method) {
    if (reg == NULL || selector == NULL || selector[0] == '\0') {
        return 0u;
    }
    return qs_objc_lookup_method_from_index(
        reg, qs_objc_find_class_by_va(reg, class_va), selector, class_method);
}

int qs_objc_add_host_class(QsObjcRegistry *reg, QsGuestMemory *mem,
                           QsHeap *heap, const char *name,
                           const char *super_name) {
    int idx;
    QsObjcClass *cls;
    if (reg == NULL || mem == NULL || heap == NULL || name == NULL ||
        name[0] == '\0') {
        return QS_ERR_ARG;
    }
    if (strlen(name) >= QS_OBJC_MAX_NAME) {
        return QS_ERR_RANGE;
    }
    idx = qs_objc_find_class_by_name(reg, name);
    if (idx < 0) {
        idx = objc_add_class(reg, name, 1, 0u, 0u);
        if (idx < 0) {
            return QS_ERR_NOMEM;
        }
    }
    cls = &reg->classes[idx];
    if (!cls->is_host) {
        return QS_OK; /* guest class with this name already exists */
    }
    if (cls->class_va == 0u || cls->meta_va == 0u) {
        int err = 0;
        uint32_t cva = qs_heap_alloc(heap, 0x40u, 8u, &err);
        uint32_t mva;
        if (cva == 0u) {
            return err != 0 ? err : QS_ERR_NOMEM;
        }
        mva = qs_heap_alloc(heap, 0x40u, 8u, &err);
        if (mva == 0u) {
            return err != 0 ? err : QS_ERR_NOMEM;
        }
        if (qs_mem_write32(mem, cva, mva) != QS_OK ||
            qs_mem_write32(mem, mva, 0u) != QS_OK) {
            return QS_ERR_UNMAPPED;
        }
        cls->class_va = cva;
        cls->meta_va = mva;
    }
    if (cls->instance_size == 0u) {
        cls->instance_size = 0x40u;
    }
    if (super_name != NULL && super_name[0] != '\0' &&
        cls->super_name[0] == '\0') {
        snprintf(cls->super_name, sizeof cls->super_name, "%s", super_name);
    }
    if (strcmp(name, "NSObject") == 0) {
        cls->super_index = -1;
    } else if (cls->super_index < 0) {
        const char *sup =
            cls->super_name[0] != '\0' ? cls->super_name : "NSObject";
        int si;
        if (strcmp(sup, name) != 0) {
            si = qs_objc_find_class_by_name(reg, sup);
            if (si >= 0) {
                cls->super_index = si;
            }
        }
    }
    return QS_OK;
}

int qs_objc_ensure_host_class(QsObjcRegistry *reg, QsGuestMemory *mem,
                              QsHeap *heap, const char *name) {
    const char *super_name;
    if (name == NULL || name[0] == '\0') {
        return QS_ERR_ARG;
    }
    super_name = strcmp(name, "NSObject") == 0 ? NULL : "NSObject";
    return qs_objc_add_host_class(reg, mem, heap, name, super_name);
}

int qs_objc_resolve_symbol(QsObjcRegistry *reg, QsGuestMemory *mem,
                           QsHeap *heap, const char *symbol,
                           uint32_t *value_out) {
    static const char class_prefix[] = "_OBJC_CLASS_$_";
    static const char meta_prefix[] = "_OBJC_METACLASS_$_";
    int is_meta = 0;
    const char *name;
    int idx, st;
    if (reg == NULL || mem == NULL || heap == NULL || symbol == NULL ||
        value_out == NULL) {
        return QS_ERR_ARG;
    }
    *value_out = 0u;
    if (strncmp(symbol, class_prefix, sizeof class_prefix - 1u) == 0) {
        name = symbol + sizeof class_prefix - 1u;
    } else if (strncmp(symbol, meta_prefix, sizeof meta_prefix - 1u) == 0) {
        name = symbol + sizeof meta_prefix - 1u;
        is_meta = 1;
    } else {
        return QS_ERR_NOT_FOUND;
    }
    if (name[0] == '\0') {
        return QS_ERR_ARG;
    }
    idx = qs_objc_find_class_by_name(reg, name);
    if (idx < 0) {
        st = qs_objc_ensure_host_class(reg, mem, heap, name);
        if (st != QS_OK) {
            return st;
        }
        idx = qs_objc_find_class_by_name(reg, name);
    }
    if (idx < 0) {
        return QS_ERR_NOT_FOUND;
    }
    if (reg->classes[idx].is_host && reg->classes[idx].class_va == 0u) {
        st = qs_objc_ensure_host_class(reg, mem, heap, name);
        if (st != QS_OK) {
            return st;
        }
    }
    *value_out = is_meta ? reg->classes[idx].meta_va
                         : reg->classes[idx].class_va;
    return *value_out != 0u ? QS_OK : QS_ERR_NOT_FOUND;
}
