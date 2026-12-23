/* Quarkstar Objective-C message-send bridge implementation. */
#include "qs_objc_bridge.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int bridge_read_u32(const QsObjcBridge *br, uint32_t addr) {
    uint32_t v = 0;
    (void)qs_mem_read32(br->mem, addr, &v);
    return v;
}

void qs_objc_bridge_init(QsObjcBridge *br, QsObjcRegistry *reg,
                         QsGuestMemory *mem, QsHeap *heap) {
    if (br == NULL) {
        return;
    }
    memset(br, 0, sizeof *br);
    br->reg = reg;
    br->mem = mem;
    br->heap = heap;
}

static void bridge_read_cstr(const QsObjcBridge *br, uint32_t addr, char *out,
                             uint32_t out_size) {
    uint32_t i = 0;
    if (out == NULL || out_size == 0u) {
        return;
    }
    out[0] = '\0';
    if (addr == 0u) {
        return;
    }
    while (i + 1u < out_size) {
        uint32_t ch = 0;
        if (qs_mem_read8(br->mem, addr + i, &ch) != QS_OK || ch == 0u) {
            break;
        }
        out[i++] = (char)ch;
    }
    out[i] = '\0';
}

/* Index of the class or metaclass VA for a receiver, or -1. Sets is_class. */
static int bridge_class_index_for_object(const QsObjcBridge *br,
                                         uint32_t receiver, int *is_class) {
    int idx;
    if (is_class != NULL) {
        *is_class = 0;
    }
    if (receiver == 0u) {
        return -1;
    }
    if (br->cfstring_size != 0u && receiver >= br->cfstring_va &&
        receiver < br->cfstring_va + br->cfstring_size &&
        ((receiver - br->cfstring_va) % 4u) == 0u) {
        return qs_objc_find_class_by_name(br->reg, "NSString");
    }
    idx = qs_objc_find_class_by_va(br->reg, receiver);
    if (idx >= 0) {
        if (is_class != NULL) {
            *is_class = 1;
        }
        return idx;
    }
    return qs_objc_find_class_by_va(br->reg, bridge_read_u32(br, receiver));
}

/* Explicit argument index 0, 1, 2, ... for msgSend vs msgSend_stret. */
static uint32_t bridge_explicit_arg(const QsObjcBridge *br, const QsCpu *cpu,
                                    int kind, int index) {
    uint32_t sp = cpu->r[13];
    uint32_t v = 0;
    if (kind == QS_OBJC_MSG_SEND_STRET) {
        if (index == 0) {
            return cpu->r[3];
        }
        (void)qs_mem_read32(br->mem,
                            (sp + 4u * (uint32_t)(index - 1)) & 0xFFFFFFFFu,
                            &v);
        return v;
    }
    if (index == 0) {
        return cpu->r[2];
    }
    if (index == 1) {
        return cpu->r[3];
    }
    (void)qs_mem_read32(br->mem,
                        (sp + 4u * (uint32_t)(index - 2)) & 0xFFFFFFFFu, &v);
    return v;
}

uint32_t qs_objc_bridge_arg(const QsObjcBridge *br, const QsCpu *cpu,
                            int kind, int index) {
    if (br == NULL || cpu == NULL || index < 0) {
        return 0u;
    }
    return bridge_explicit_arg(br, cpu, kind, index);
}

void qs_objc_bridge_set_host_hook(QsObjcBridge *br, QsObjcHostHook hook,
                                  void *user) {
    if (br != NULL) {
        br->host_hook = hook;
        br->host_hook_user = user;
    }
}

void qs_objc_bridge_set_cfstring_range(QsObjcBridge *br, uint32_t va,
                                       uint32_t size) {
    if (br != NULL) {
        br->cfstring_va = va;
        br->cfstring_size = size;
    }
}

static int bridge_alloc_object(QsObjcBridge *br, const QsObjcClass *cls,
                               uint32_t *out) {
    int err = 0;
    uint32_t size;
    uint32_t obj;
    uint32_t isa;
    *out = 0u;
    if (br->heap == NULL || cls == NULL) {
        return QS_OK;
    }
    size = cls->instance_size > 0x40u ? cls->instance_size : 0x40u;
    obj = qs_heap_alloc(br->heap, size, 8u, &err);
    if (obj == 0u) {
        return err != 0 ? err : QS_ERR_NOMEM;
    }
    isa = cls->class_va != 0u ? cls->class_va : cls->meta_va;
    (void)qs_mem_write32(br->mem, obj, isa);
    *out = obj;
    return QS_OK;
}

static int bridge_kind_of(const QsObjcRegistry *reg, int idx,
                          uint32_t target_va, int *matched) {
    uint32_t depth = 0;
    *matched = 0;
    while (idx >= 0 && (uint32_t)idx < reg->class_count && depth++ < 256u) {
        const QsObjcClass *cls = &reg->classes[idx];
        if (cls->class_va == target_va) {
            *matched = 1;
            return QS_OK;
        }
        idx = cls->super_index;
    }
    return QS_OK;
}

int qs_objc_bridge_selector_is_generic(const char *selector) {
    if (selector == NULL) {
        return 0;
    }
    if (strcmp(selector, "alloc") == 0 || strcmp(selector, "new") == 0 ||
        strcmp(selector, "allocWithZone:") == 0 ||
        strcmp(selector, "class") == 0 ||
        strcmp(selector, "superclass") == 0 ||
        strcmp(selector, "respondsToSelector:") == 0 ||
        strcmp(selector, "respondsToSelector:withObject:") == 0 ||
        strcmp(selector, "isKindOfClass:") == 0 ||
        strcmp(selector, "isMemberOfClass:") == 0 ||
        strcmp(selector, "retain") == 0 ||
        strcmp(selector, "autorelease") == 0 ||
        strcmp(selector, "retainAutorelease") == 0 ||
        strcmp(selector, "retainAutoreleaseReturnValue") == 0 ||
        strcmp(selector, "autoreleaseReturnValue") == 0 ||
        strcmp(selector, "retainAutoreleasedReturnValue") == 0 ||
        strcmp(selector, "self") == 0 ||
        strcmp(selector, "release") == 0 ||
        strcmp(selector, "dealloc") == 0 ||
        strcmp(selector, "drain") == 0 ||
        strcmp(selector, "finalize") == 0 ||
        strcmp(selector, "hash") == 0 ||
        strcmp(selector, "isEqual:") == 0 ||
        strcmp(selector, "isEqualToString:") == 0 ||
        strcmp(selector, "copy") == 0 ||
        strcmp(selector, "mutableCopy") == 0 ||
        strcmp(selector, "description") == 0 ||
        strcmp(selector, "debugDescription") == 0 ||
        strcmp(selector, "timeIntervalSince1970") == 0 ||
        strcmp(selector, "count") == 0 || strcmp(selector, "length") == 0 ||
        strcmp(selector, "integerValue") == 0 ||
        strcmp(selector, "intValue") == 0 ||
        strcmp(selector, "unsignedIntValue") == 0 ||
        strcmp(selector, "BOOLValue") == 0 ||
        strcmp(selector, "objectAtIndex:") == 0 ||
        strcmp(selector, "objectForKey:") == 0 ||
        strcmp(selector, "addObject:") == 0 ||
        strcmp(selector, "removeObject:") == 0 ||
        strcmp(selector, "removeAllObjects") == 0 ||
        strcmp(selector, "addSubview:") == 0 ||
        strcmp(selector, "removeFromSuperview") == 0 ||
        strcmp(selector, "setNeedsDisplay") == 0 ||
        strcmp(selector, "setHidden:") == 0 ||
        strcmp(selector, "setFrame:") == 0 ||
        strcmp(selector, "addTarget:action:forControlEvents:") == 0) {
        return 1;
    }
    if (strncmp(selector, "init", 4u) == 0) {
        return 1;
    }
    return 0;
}

static int bridge_host_fallback(QsObjcBridge *br, QsCpu *cpu, int kind,
                                uint32_t receiver, int cls_idx, int is_class,
                                const char *selector) {
    const QsObjcClass *cls =
        cls_idx >= 0 ? qs_objc_class_at(br->reg, (uint32_t)cls_idx) : NULL;
    uint32_t arg0 = bridge_explicit_arg(br, cpu, kind, 0);
    char sel_arg[QS_OBJC_MAX_SELECTOR];
    br->host_fallbacks++;

    if (strcmp(selector, "alloc") == 0 || strcmp(selector, "new") == 0 ||
        strcmp(selector, "allocWithZone:") == 0) {
        uint32_t obj = 0u;
        int st = bridge_alloc_object(br, cls, &obj);
        if (st != QS_OK) {
            return st;
        }
        cpu->r[0] = obj;
        return QS_OK;
    }
    if (strcmp(selector, "class") == 0) {
        cpu->r[0] = is_class
                        ? (cls != NULL ? cls->class_va : 0u)
                        : (uint32_t)bridge_read_u32(br, receiver);
        return QS_OK;
    }
    if (strcmp(selector, "superclass") == 0) {
        if (cls != NULL && cls->super_index >= 0) {
            const QsObjcClass *sup =
                qs_objc_class_at(br->reg, (uint32_t)cls->super_index);
            cpu->r[0] = sup != NULL ? sup->class_va : 0u;
        } else {
            cpu->r[0] = cls != NULL ? cls->superclass_va : 0u;
        }
        return QS_OK;
    }
    if (strcmp(selector, "respondsToSelector:") == 0) {
        bridge_read_cstr(br, arg0, sel_arg, sizeof sel_arg);
        cpu->r[0] =
            qs_objc_lookup_method_from_index(br->reg, cls_idx, sel_arg,
                                             is_class) != 0u
                ? 1u
                : 0u;
        return QS_OK;
    }
    if (strcmp(selector, "respondsToSelector:withObject:") == 0) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (strcmp(selector, "isKindOfClass:") == 0) {
        int matched = 0;
        (void)bridge_kind_of(br->reg, cls_idx, arg0, &matched);
        cpu->r[0] = matched != 0 ? 1u : 0u;
        return QS_OK;
    }
    if (strcmp(selector, "isMemberOfClass:") == 0) {
        cpu->r[0] = (cls != NULL && cls->class_va == arg0) ? 1u : 0u;
        return QS_OK;
    }
    if (strcmp(selector, "retain") == 0 ||
        strcmp(selector, "autorelease") == 0 ||
        strcmp(selector, "retainAutorelease") == 0 ||
        strcmp(selector, "retainAutoreleaseReturnValue") == 0 ||
        strcmp(selector, "autoreleaseReturnValue") == 0 ||
        strcmp(selector, "retainAutoreleasedReturnValue") == 0 ||
        strcmp(selector, "self") == 0) {
        cpu->r[0] = receiver;
        return QS_OK;
    }
    if (strncmp(selector, "init", 4u) == 0) {
        cpu->r[0] = receiver;
        return QS_OK;
    }
    if (strcmp(selector, "release") == 0 || strcmp(selector, "dealloc") == 0 ||
        strcmp(selector, "drain") == 0 || strcmp(selector, "finalize") == 0) {
        return QS_OK;
    }
    if (strcmp(selector, "hash") == 0) {
        cpu->r[0] = receiver;
        return QS_OK;
    }
    if (strcmp(selector, "isEqual:") == 0 ||
        strcmp(selector, "isEqualToString:") == 0) {
        cpu->r[0] = arg0 == receiver ? 1u : 0u;
        return QS_OK;
    }
    if (strcmp(selector, "copy") == 0 ||
        strcmp(selector, "mutableCopy") == 0) {
        cpu->r[0] = receiver;
        return QS_OK;
    }
    if (strcmp(selector, "description") == 0 ||
        strcmp(selector, "debugDescription") == 0 ||
        strcmp(selector, "timeIntervalSince1970") == 0 ||
        strcmp(selector, "count") == 0 || strcmp(selector, "length") == 0 ||
        strcmp(selector, "integerValue") == 0 ||
        strcmp(selector, "intValue") == 0 ||
        strcmp(selector, "unsignedIntValue") == 0 ||
        strcmp(selector, "BOOLValue") == 0 ||
        strcmp(selector, "objectAtIndex:") == 0 ||
        strcmp(selector, "objectForKey:") == 0) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    /* Void host stubs that leave r0 untouched (same as the reference). */
    if (strcmp(selector, "addObject:") == 0 ||
        strcmp(selector, "removeObject:") == 0 ||
        strcmp(selector, "removeAllObjects") == 0 ||
        strcmp(selector, "addSubview:") == 0 ||
        strcmp(selector, "removeFromSuperview") == 0 ||
        strcmp(selector, "setNeedsDisplay") == 0 ||
        strcmp(selector, "setHidden:") == 0 ||
        strcmp(selector, "setFrame:") == 0 ||
        strcmp(selector, "addTarget:action:forControlEvents:") == 0) {
        return QS_OK;
    }
    br->missing_selectors++;
    snprintf(br->last_missing, sizeof br->last_missing, "%s.%s",
             cls != NULL ? cls->name : "<nil>", selector);
    cpu->r[0] = 0u;
    return QS_OK;
}

int qs_objc_bridge_msg_send(QsObjcBridge *br, QsCpu *cpu, int kind) {
    uint32_t receiver = 0u;
    uint32_t selector_ptr = 0u;
    uint32_t imp;
    int is_class = 0;
    int cls_idx = -1;
    int lookup_idx = -1;
    int st;
    char selector[QS_OBJC_MAX_SELECTOR];

    if (br == NULL || cpu == NULL || br->reg == NULL || br->mem == NULL) {
        return QS_ERR_ARG;
    }
    if (kind != QS_OBJC_MSG_SEND && kind != QS_OBJC_MSG_SEND_STRET &&
        kind != QS_OBJC_MSG_SEND_SUPER2) {
        return QS_ERR_ARG;
    }
    br->msg_calls++;

    if (kind == QS_OBJC_MSG_SEND_SUPER2) {
        uint32_t super_ptr = cpu->r[0];
        uint32_t start_class;
        int start_idx;
        receiver = bridge_read_u32(br, super_ptr);
        start_class =
            bridge_read_u32(br, (super_ptr + 4u) & 0xFFFFFFFFu);
        selector_ptr = cpu->r[1];
        cpu->r[0] = receiver;
        start_idx = qs_objc_find_class_by_va(br->reg, start_class);
        is_class = qs_objc_find_class_by_va(br->reg, receiver) >= 0;
        lookup_idx = start_idx;
        if (start_idx >= 0) {
            const QsObjcClass *sc =
                qs_objc_class_at(br->reg, (uint32_t)start_idx);
            if (sc != NULL && sc->super_index >= 0) {
                lookup_idx = sc->super_index;
            }
        }
        cls_idx = start_idx;
        if (receiver != 0u) {
            int ri = qs_objc_find_class_by_va(br->reg, receiver);
            if (ri >= 0) {
                cls_idx = ri;
            } else {
                int oi = qs_objc_find_class_by_va(
                    br->reg, bridge_read_u32(br, receiver));
                if (oi >= 0) {
                    cls_idx = oi;
                }
            }
        }
    } else {
        selector_ptr =
            kind == QS_OBJC_MSG_SEND_STRET ? cpu->r[2] : cpu->r[1];
        receiver = kind == QS_OBJC_MSG_SEND_STRET ? cpu->r[1] : cpu->r[0];
        if (receiver == 0u) {
            if (getenv("QS_TRACE_OBJC_NIL") != NULL) {
                bridge_read_cstr(br, selector_ptr, selector, sizeof selector);
                fprintf(stderr, "QS_OBJC_NIL -%s lr=0x%08x%s", selector, (unsigned)cpu->r[14], "\n");
                fflush(stderr);
            }
            cpu->r[0] = 0u;
            return QS_OK;
        }
        cls_idx = bridge_class_index_for_object(br, receiver, &is_class);
        if (cls_idx < 0) {
            br->missing_selectors++;
            snprintf(br->last_missing, sizeof br->last_missing,
                     "<unknown-receiver:0x%08x>", (unsigned)receiver);
            cpu->r[0] = 0u;
            return QS_OK;
        }
        lookup_idx = cls_idx;
    }

    bridge_read_cstr(br, selector_ptr, selector, sizeof selector);
    imp = qs_objc_lookup_method_from_index(br->reg, lookup_idx, selector,
                                           is_class);
    {
        const QsObjcClass *tc = cls_idx >= 0
                                    ? qs_objc_class_at(br->reg, (uint32_t)cls_idx)
                                    : NULL;
        const char *flt = getenv("QS_TRACE_OBJC_FILTER");
        int show = getenv("QS_TRACE_OBJC") != NULL;
        if (!show && flt != NULL && flt[0] != '\0') {
            const char *fp = flt;
            while (*fp != '\0') {
                const char *fe = strchr(fp, ',');
                size_t flen = fe != NULL ? (size_t)(fe - fp) : strlen(fp);
                if (flen > 0u &&
                    ((tc != NULL && strncmp(tc->name, fp, flen) == 0 &&
                      tc->name[flen] == '\0') ||
                     (strlen(selector) == flen &&
                      strncmp(selector, fp, flen) == 0))) {
                    show = 1;
                    break;
                }
                if (fe == NULL) break;
                fp = fe + 1;
            }
        }
        if (!show) {
            const char *lrmin = getenv("QS_TRACE_LR_MIN");
            const char *lrmax = getenv("QS_TRACE_LR_MAX");
            if (lrmin != NULL && lrmax != NULL) {
                unsigned long lo = strtoul(lrmin, NULL, 0);
                unsigned long hi = strtoul(lrmax, NULL, 0);
                unsigned long lr = (unsigned long)(cpu->r[14] & ~1u);
                if (lr >= lo && lr <= hi) show = 1;
            }
        }
        if (show) {
            fprintf(stderr, "QS_OBJC %s %s -%s recv=0x%08x imp=0x%08x lr=0x%08x\n",
                    is_class ? "+" : "-", tc != NULL ? tc->name : "?", selector,
                    (unsigned)receiver, (unsigned)imp, (unsigned)cpu->r[14]);
            fflush(stderr);
        }
    }
    if (imp != 0u) {
        br->guest_dispatches++;
        cpu->r[15] = imp & ~1u;
        return QS_REDIRECT;
    }
    if (br->host_hook != NULL) {
        QsObjcHostCall call;
        call.bridge = br;
        call.cpu = cpu;
        call.kind = kind;
        call.receiver = receiver;
        call.cls_idx = cls_idx;
        call.is_class = is_class;
        call.cls = cls_idx >= 0
                      ? qs_objc_class_at(br->reg, (uint32_t)cls_idx)
                      : NULL;
        call.selector = selector;
        call.handled = 0;
        st = br->host_hook(br->host_hook_user, &call);
        if (call.handled) {
            if (getenv("QS_TRACE_OBJC") != NULL) {
                fprintf(stderr, "QS_OBJC_HOST %s -%s -> r0=0x%08x st=%d\n",
                        call.cls != NULL ? call.cls->name : "?", selector,
                        (unsigned)cpu->r[0], st);
                fflush(stderr);
            }
            return st;
        }
    }
    st = bridge_host_fallback(br, cpu, kind, receiver, cls_idx, is_class,
                                selector);
    if (getenv("QS_TRACE_OBJC") != NULL) {
        fprintf(stderr, "QS_OBJC_FALLBACK -%s -> r0=0x%08x st=%d\n", selector,
                (unsigned)cpu->r[0], st);
        fflush(stderr);
    }
    return st;
}

/* ---- import shims ------------------------------------------------------ */

static int shim_msg_send(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return qs_objc_bridge_msg_send((QsObjcBridge *)user, cpu,
                                   QS_OBJC_MSG_SEND);
}

static int shim_msg_send_stret(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return qs_objc_bridge_msg_send((QsObjcBridge *)user, cpu,
                                   QS_OBJC_MSG_SEND_STRET);
}

static int shim_msg_send_super2(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return qs_objc_bridge_msg_send((QsObjcBridge *)user, cpu,
                                   QS_OBJC_MSG_SEND_SUPER2);
}

static int shim_get_class(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsObjcBridge *br = (QsObjcBridge *)user;
    char name[QS_OBJC_MAX_NAME];
    int idx;
    (void)mem;
    if (br == NULL || br->reg == NULL || br->mem == NULL) {
        return QS_ERR_ARG;
    }
    bridge_read_cstr(br, cpu->r[0], name, sizeof name);
    idx = qs_objc_find_class_by_name(br->reg, name);
    cpu->r[0] = idx >= 0 ? qs_objc_class_at(br->reg, (uint32_t)idx)->class_va
                         : 0u;
    return QS_OK;
}

static int shim_identity(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    return QS_OK;
}

static int shim_release(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsObjcBridge *br = (QsObjcBridge *)user;
    if (br != NULL) {
        br->release_calls++;
    }
    (void)cpu;
    (void)mem;
    return QS_OK;
}

static int shim_store_strong(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    if (cpu->r[0] != 0u) {
        return qs_mem_write32(mem, cpu->r[0], cpu->r[1]);
    }
    return QS_OK;
}

static int shim_get_property(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t v = 0;
    int st;
    (void)user;
    st = qs_mem_read32(mem, (cpu->r[0] + cpu->r[2]) & 0xFFFFFFFFu, &v);
    if (st != QS_OK) {
        return st;
    }
    cpu->r[0] = v;
    return QS_OK;
}

static int shim_set_property(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    return qs_mem_write32(mem, (cpu->r[0] + cpu->r[2]) & 0xFFFFFFFFu,
                          cpu->r[3]);
}

static int shim_copy_struct(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    uint8_t buf[64];
    uint32_t done = 0;
    (void)user;
    while (done < cpu->r[2]) {
        uint32_t chunk = cpu->r[2] - done;
        int st;
        if (chunk > (uint32_t)sizeof buf) {
            chunk = (uint32_t)sizeof buf;
        }
        st = qs_mem_read(mem, cpu->r[1] + done, buf, chunk);
        if (st != QS_OK) {
            return st;
        }
        st = qs_mem_write(mem, cpu->r[0] + done, buf, chunk);
        if (st != QS_OK) {
            return st;
        }
        done += chunk;
    }
    return QS_OK;
}

static int shim_begin_catch(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    return QS_OK;
}

static int shim_end_catch(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    return QS_OK;
}

static int shim_sync_enter(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsObjcBridge *br = (QsObjcBridge *)user;
    (void)mem;
    if (br != NULL) {
        if (br->sync_depth == 0u) {
            br->sync_object = cpu->r[0];
            br->sync_depth = 1u;
        } else if (br->sync_object == cpu->r[0]) {
            br->sync_depth++;
        } else {
            br->sync_mismatches++;
        }
        br->sync_enters++;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_sync_exit(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsObjcBridge *br = (QsObjcBridge *)user;
    (void)mem;
    if (br != NULL) {
        if (br->sync_depth > 0u && br->sync_object == cpu->r[0]) {
            br->sync_depth--;
        } else {
            br->sync_mismatches++;
        }
        br->sync_exits++;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_retain(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsObjcBridge *br = (QsObjcBridge *)user;
    (void)cpu;
    (void)mem;
    if (br != NULL) {
        br->retain_calls++;
    }
    return QS_OK;
}

static int shim_autorelease(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsObjcBridge *br = (QsObjcBridge *)user;
    (void)cpu;
    (void)mem;
    if (br != NULL) {
        br->autorelease_calls++;
    }
    return QS_OK;
}

static int shim_pool_push(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsObjcBridge *br = (QsObjcBridge *)user;
    (void)cpu;
    (void)mem;
    if (br != NULL) {
        br->autorelease_pushes++;
    }
    return QS_OK;
}

static int shim_pool_pop(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsObjcBridge *br = (QsObjcBridge *)user;
    (void)cpu;
    (void)mem;
    if (br != NULL) {
        br->autorelease_pops++;
    }
    return QS_OK;
}

/* Blocks: global/heap blocks pass through; stack blocks are copied to the
 * guest heap (flags NEEDS_FREE, descriptor size at block+16 -> desc+4). */
#define QS_BLOCK_NEEDS_FREE 0x01000000u
#define QS_BLOCK_IS_GLOBAL 0x10000000u

uint32_t qs_objc_bridge_block_copy(QsObjcBridge *br, uint32_t block) {
    uint32_t flags = 0u, desc = 0u, size = 0u;
    uint8_t buf[16384];
    int err = QS_OK;
    uint32_t copy;
    if (br == NULL || br->mem == NULL || br->heap == NULL || block == 0u) {
        return 0u;
    }
    if (qs_mem_read32(br->mem, block + 4u, &flags) != QS_OK ||
        (flags & (QS_BLOCK_NEEDS_FREE | QS_BLOCK_IS_GLOBAL)) != 0u) {
        return block;
    }
    if (qs_mem_read32(br->mem, block + 16u, &desc) != QS_OK || desc == 0u ||
        qs_mem_read32(br->mem, desc + 4u, &size) != QS_OK || size < 16u ||
        size > (uint32_t)sizeof buf) {
        return block;
    }
    if (qs_mem_read(br->mem, block, buf, size) != QS_OK) {
        return block;
    }
    flags |= QS_BLOCK_NEEDS_FREE;
    memcpy(buf + 4u, &flags, 4u);
    copy = qs_heap_alloc(br->heap, size, 8u, &err);
    if (copy == 0u) {
        return 0u;
    }
    if (qs_mem_write(br->mem, copy, buf, size) != QS_OK) {
        (void)qs_heap_free(br->heap, copy);
        return 0u;
    }
    return copy;
}

void qs_objc_bridge_block_release(QsObjcBridge *br, uint32_t block) {
    uint32_t flags = 0u;
    if (br == NULL || br->mem == NULL || br->heap == NULL || block == 0u) {
        return;
    }
    if (qs_mem_read32(br->mem, block + 4u, &flags) == QS_OK &&
        (flags & QS_BLOCK_NEEDS_FREE) != 0u) {
        (void)qs_heap_free(br->heap, block);
    }
}

static int shim_block_copy(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsObjcBridge *br = (QsObjcBridge *)user;
    uint32_t block = cpu->r[0];
    (void)mem;
    if (block == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    cpu->r[0] = qs_objc_bridge_block_copy(br, block);
    return cpu->r[0] != 0u ? QS_OK : QS_ERR_NOMEM;
}

static int shim_block_release(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsObjcBridge *br = (QsObjcBridge *)user;
    (void)mem;
    qs_objc_bridge_block_release(br, cpu->r[0]);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_noop(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    return QS_OK;
}

static int shim_class_get_method_impl(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsObjcBridge *br = (QsObjcBridge *)user;
    char selector[QS_OBJC_MAX_SELECTOR];
    (void)mem;
    if (br == NULL || br->reg == NULL || br->mem == NULL) {
        return QS_ERR_ARG;
    }
    bridge_read_cstr(br, cpu->r[1], selector, sizeof selector);
    cpu->r[0] = qs_objc_lookup_method(br->reg, cpu->r[0], selector, 0);
    return QS_OK;
}

static int shim_class_responds(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    int st = shim_class_get_method_impl(user, cpu, mem);
    if (st == QS_OK) {
        cpu->r[0] = cpu->r[0] != 0u ? 1u : 0u;
    }
    return st;
}

static int shim_exception_throw(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    return QS_ERR_UNSUPPORTED;
}

int qs_objc_bridge_register(QsImportBridge *b, QsObjcBridge *br) {
    struct Entry {
        const char *name;
        QsImportFn fn;
    };
    static const struct Entry entries[] = {
        {"_objc_msgSend", shim_msg_send},
        {"_objc_msgSend_stret", shim_msg_send_stret},
        {"_objc_msgSendSuper2", shim_msg_send_super2},
        {"_objc_getClass", shim_get_class},
        {"_sel_registerName", shim_identity},
        {"_objc_retain", shim_retain},
        {"_objc_retainAutorelease", shim_identity},
        {"_objc_retainAutoreleaseReturnValue", shim_identity},
        {"_objc_retainAutoreleasedReturnValue", shim_identity},
        {"_objc_autorelease", shim_autorelease},
        {"_objc_autoreleasePoolPush", shim_pool_push},
        {"_objc_autoreleasePoolPop", shim_pool_pop},
        {"_objc_autoreleaseReturnValue", shim_identity},
        {"_objc_retainBlock", shim_identity},
        {"_objc_release", shim_release},
        {"_objc_storeStrong", shim_store_strong},
        {"_objc_getProperty", shim_get_property},
        {"_objc_setProperty", shim_set_property},
        {"_objc_setProperty_nonatomic", shim_set_property},
        {"_objc_copyStruct", shim_copy_struct},
        {"_objc_begin_catch", shim_begin_catch},
        {"_objc_end_catch", shim_end_catch},
        {"_objc_sync_enter", shim_sync_enter},
        {"_objc_sync_exit", shim_sync_exit},
        {"_objc_enumerationMutation", shim_noop},
        {"_objc_terminate", shim_noop},
        {"_class_getMethodImplementation", shim_class_get_method_impl},
        {"_class_respondsToSelector", shim_class_responds},
        {"_objc_exception_throw", shim_exception_throw},
        {"_objc_exception_rethrow", shim_exception_throw},
        {"__Block_copy", shim_block_copy},
        {"__Block_release", shim_block_release},
        {"__Block_object_assign", shim_noop},
        {"__Block_object_dispose", shim_noop},
    };
    uint32_t i;
    if (b == NULL || br == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0; i < (uint32_t)(sizeof entries / sizeof entries[0]); i++) {
        int st = qs_import_register(b, entries[i].name, entries[i].fn, br);
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}
