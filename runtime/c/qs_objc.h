/* Quarkstar guest Objective-C metadata registry (C runtime).
 * Original code; no game data. Parses the guest's __objc_classlist,
 * __objc_catlist, protocol/selref/classref sections from loaded guest memory
 * and provides class/method lookup over the class hierarchy.
 */
#ifndef QS_OBJC_H
#define QS_OBJC_H

#include <stdint.h>

#include "qs_heap.h"
#include "qs_loader.h"

#define QS_OBJC_MAX_SELECTOR 80u
#define QS_OBJC_MAX_NAME 96u

typedef struct QsObjcMethod {
    char selector[QS_OBJC_MAX_SELECTOR];
    uint32_t imp;
} QsObjcMethod;

typedef struct QsObjcClass {
    char name[QS_OBJC_MAX_NAME];
    char super_name[QS_OBJC_MAX_NAME];
    uint32_t class_va;
    uint32_t meta_va;
    uint32_t ro_va;
    uint32_t superclass_va;
    uint32_t instance_size;
    int is_host;
    int super_index; /* index in classes array, -1 if none */
    QsObjcMethod *methods;
    uint32_t method_count;
    uint32_t method_cap;
    QsObjcMethod *class_methods;
    uint32_t class_method_count;
    uint32_t class_method_cap;
} QsObjcClass;

typedef struct QsObjcRegistry {
    QsObjcClass *classes;
    uint32_t class_count;
    uint32_t class_cap;
    QsGuestMemory *mem;
    uint32_t category_count;
    uint32_t protocol_count;
    uint32_t selref_count;
    uint32_t classref_count;
    char error[160];
} QsObjcRegistry;

/* Parse guest ObjC metadata. Returns QS_OK even when the image has no ObjC
 * sections; malformed entries are skipped. */
int qs_objc_parse(QsObjcRegistry *reg, QsGuestMemory *mem,
                  const QsLoadedImage *img);
void qs_objc_destroy(QsObjcRegistry *reg);

/* Return a class index, or -1 if not found. */
int qs_objc_find_class_by_name(const QsObjcRegistry *reg, const char *name);
int qs_objc_find_class_by_va(const QsObjcRegistry *reg, uint32_t va);
QsObjcClass *qs_objc_class_at(QsObjcRegistry *reg, uint32_t index);

/* Ensure a host class (and its metaclass VA) exists. Allocates the class and
 * metaclass guest objects from heap when absent; installs a superclass link
 * when the named superclass already exists. Returns QS_OK. */
int qs_objc_add_host_class(QsObjcRegistry *reg, QsGuestMemory *mem,
                           QsHeap *heap, const char *name,
                           const char *super_name);
/* Same, defaulting the superclass to NSObject (except NSObject itself). */
int qs_objc_ensure_host_class(QsObjcRegistry *reg, QsGuestMemory *mem,
                              QsHeap *heap, const char *name);
/* Resolve _OBJC_CLASS_$_Name / _OBJC_METACLASS_$_Name to a host class VA. */
int qs_objc_resolve_symbol(QsObjcRegistry *reg, QsGuestMemory *mem,
                           QsHeap *heap, const char *symbol,
                           uint32_t *value_out);

/* Look up a method IMP by class VA (class or metaclass VA accepted) and
 * selector name; class_method selects the metaclass method list. Returns 0
 * when absent. */
uint32_t qs_objc_lookup_method(const QsObjcRegistry *reg, uint32_t class_va,
                               const char *selector, int class_method);
/* Same lookup starting at a known class index (walks super_index chain). */
uint32_t qs_objc_lookup_method_from_index(const QsObjcRegistry *reg, int index,
                                          const char *selector,
                                          int class_method);

#endif
