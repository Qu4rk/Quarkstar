/* Quarkstar Foundation / CoreFoundation / UIKit host shims (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the reference
 * runtime FoundationRuntime and geometry/callback parts of UIKitRuntime.
 */
#include "qs_foundation.h"
#include "qs_threads.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define QS_STR_MAX_BYTES 1048576u

/* ---------------------------------------------------------------- helpers */

static float f32_from_bits(uint32_t bits) {
    float value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static uint32_t bits_from_f32(float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

static uint64_t f64_from_bits(uint32_t lo, uint32_t hi) {
    uint64_t u = ((uint64_t)hi << 32) | lo;
    double value;
    memcpy(&value, &u, sizeof value);
    return (uint64_t)value;
}

static double f64_double_from_bits(uint32_t lo, uint32_t hi) {
    uint64_t u = ((uint64_t)hi << 32) | lo;
    double value;
    memcpy(&value, &u, sizeof value);
    return value;
}

static void put_f32(QsFoundation *f, uint32_t addr, float value) {
    (void)qs_mem_write32(f->mem, addr, bits_from_f32(value));
}

static void put_u32(QsFoundation *f, uint32_t addr, uint32_t value) {
    if (addr != 0u) {
        (void)qs_mem_write32(f->mem, addr, value);
    }
}

static int guest_cstr(QsFoundation *f, uint32_t addr, char *out, uint32_t cap) {
    uint32_t i;
    if (out == NULL || cap == 0u) {
        return QS_ERR_ARG;
    }
    out[0] = '\0';
    if (addr == 0u) {
        return QS_OK;
    }
    for (i = 0u; i + 1u < cap && i < 1024u; i++) {
        uint32_t ch = 0u;
        if (qs_mem_read8(f->mem, (addr + i) & 0xFFFFFFFFu, &ch) != QS_OK) {
            out[i] = '\0';
            return QS_ERR_UNMAPPED;
        }
        out[i] = (char)ch;
        if (ch == 0u) {
            return QS_OK;
        }
    }
    out[cap - 1u] = '\0';
    return QS_OK;
}

static int ensure_scratch(QsFoundation *f, uint32_t need) {
    uint8_t *p;
    uint32_t cap;
    if (need <= f->scratch_cap) {
        return QS_OK;
    }
    cap = f->scratch_cap == 0u ? 256u : f->scratch_cap;
    while (cap < need) {
        if (cap > (UINT32_MAX / 2u)) {
            return QS_ERR_NOMEM;
        }
        cap *= 2u;
    }
    p = (uint8_t *)realloc(f->scratch, (size_t)cap);
    if (p == NULL) {
        return QS_ERR_NOMEM;
    }
    f->scratch = p;
    f->scratch_cap = cap;
    return QS_OK;
}

static int cfstring_bytes(QsFoundation *f, uint32_t addr, const uint8_t **data,
                          uint32_t *len) {
    uint32_t cstr = 0, n = 0;
    int st;
    if (f->cfstring_size == 0u || addr < f->cfstring_va ||
        addr + 16u > f->cfstring_va + f->cfstring_size ||
        ((addr - f->cfstring_va) % 4u) != 0u) {
        return QS_ERR_NOT_FOUND;
    }
    if (qs_mem_read32(f->mem, addr + 4u, &n) != QS_OK) {
        return QS_ERR_UNMAPPED; /* layout: flags@+4 is length? handled below */
    }
    /* Guest __cfstring layout matches the reference: flags@+4, cstr@+8,
     * length@+12. */
    if (qs_mem_read32(f->mem, addr + 8u, &cstr) != QS_OK ||
        qs_mem_read32(f->mem, addr + 12u, &n) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    if (n > QS_STR_MAX_BYTES) {
        return QS_ERR_RANGE;
    }
    st = ensure_scratch(f, n + 1u);
    if (st != QS_OK) {
        return st;
    }
    if (n > 0u && cstr != 0u) {
        st = qs_mem_read(f->mem, cstr, f->scratch, n);
        if (st != QS_OK) {
            return st;
        }
    }
    f->scratch[n] = 0u;
    *data = f->scratch;
    *len = n;
    return QS_OK;
}

static int extract_bytes(QsFoundation *f, uint32_t addr, const uint8_t **data,
                         uint32_t *len) {
    const QsHostObject *obj;
    char tmp[1025];
    int st;
    if (data == NULL || len == NULL) {
        return QS_ERR_ARG;
    }
    *data = (const uint8_t *)"";
    *len = 0u;
    if (addr == 0u) {
        return QS_ERR_NOT_FOUND;
    }
    if (cfstring_bytes(f, addr, data, len) == QS_OK) {
        return QS_OK;
    }
    obj = qs_foundation_find_host(f, addr);
    if (obj != NULL &&
        (obj->kind == QS_HOST_STRING || obj->kind == QS_HOST_URL ||
         obj->kind == QS_HOST_BUNDLE || obj->kind == QS_HOST_DATA)) {
        *data = obj->bytes != NULL ? obj->bytes : (const uint8_t *)"";
        *len = obj->len;
        return QS_OK;
    }
    st = guest_cstr(f, addr, tmp, sizeof tmp);
    if (st != QS_OK) {
        return st;
    }
    *len = (uint32_t)strlen(tmp);
    st = ensure_scratch(f, *len + 1u);
    if (st != QS_OK) {
        return st;
    }
    memcpy(f->scratch, tmp, (size_t)*len + 1u);
    *data = f->scratch;
    return QS_OK;
}

int qs_foundation_read_string(QsFoundation *f, uint32_t addr, char *out,
                              uint32_t cap) {
    const uint8_t *data = NULL;
    uint32_t len = 0;
    int st;
    if (f == NULL || out == NULL || cap == 0u) {
        return QS_ERR_ARG;
    }
    out[0] = '\0';
    st = extract_bytes(f, addr, &data, &len);
    if (st != QS_OK) {
        return st;
    }
    if (len >= cap) {
        len = cap - 1u;
    }
    memcpy(out, data, len);
    out[len] = '\0';
    return QS_OK;
}

static int set_object_bytes(QsHostObject *obj, const uint8_t *data,
                            uint32_t len) {
    uint32_t cap;
    uint8_t *p;
    if (len + 1u > obj->cap) {
        cap = obj->cap == 0u ? 16u : obj->cap;
        while (cap < len + 1u) {
            if (cap > (UINT32_MAX / 2u)) {
                return QS_ERR_NOMEM;
            }
            cap *= 2u;
        }
        p = (uint8_t *)realloc(obj->bytes, (size_t)cap);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        obj->bytes = p;
        obj->cap = cap;
    }
    if (len > 0u && data != NULL) {
        memcpy(obj->bytes, data, len);
    }
    obj->bytes[len] = 0u;
    obj->len = len;
    obj->c_buffer = 0u;
    return QS_OK;
}

static int items_reserve(QsHostObject *obj, uint32_t need) {
    uint32_t cap;
    uint32_t *p;
    if (need <= obj->item_cap) {
        return QS_OK;
    }
    cap = obj->item_cap == 0u ? 4u : obj->item_cap;
    while (cap < need) {
        if (cap > (UINT32_MAX / 2u)) {
            return QS_ERR_NOMEM;
        }
        cap *= 2u;
    }
    p = (uint32_t *)realloc(obj->items, (size_t)cap * sizeof *p);
    if (p == NULL) {
        return QS_ERR_NOMEM;
    }
    obj->items = p;
    obj->item_cap = cap;
    return QS_OK;
}

static int items_push(QsHostObject *obj, uint32_t value) {
    int st = items_reserve(obj, obj->item_count + 1u);
    if (st != QS_OK) {
        return st;
    }
    obj->items[obj->item_count++] = value;
    return QS_OK;
}

const QsHostObject *qs_foundation_find_host(const QsFoundation *f,
                                            uint32_t obj) {
    uint32_t i;
    if (f == NULL || obj == 0u) {
        return NULL;
    }
    for (i = 0u; i < f->object_count; i++) {
        if (f->objects[i].obj == obj) {
            return &f->objects[i];
        }
    }
    return NULL;
}

static int is_ui_view_class(const char *cls) {
    static const char *const names[] = {
        "UIView", "UIWindow", "UIViewController", "UIResponder",
        "UITextField", "UILabel", "UIButton", "UIImageView",
        "UIScrollView", "UIActivityIndicatorView", "UITableView",
        "UITableViewCell", "UIAlertView", "UIActionSheet", "UISwitch",
        "UISlider", "UIPickerView", "UIToolbar", "UINavigationBar",
        "UITabBar", "UIWebView", "UIPageControl", "UIControl",
        "UISegmentedControl", "UITextView", "GenericView",
        "GenericGLView", "GenericGLViewController", "MainGLView",
        "UINavigationController", "UITabBarController"
    };
    size_t i;
    if (cls == NULL) {
        return 0;
    }
    for (i = 0u; i < sizeof names / sizeof names[0]; i++) {
        if (strcmp(cls, names[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

static int kind_for_class(const char *cls) {
    if (strcmp(cls, "NSString") == 0 || strcmp(cls, "NSMutableString") == 0) {
        return QS_HOST_STRING;
    }
    if (strcmp(cls, "NSArray") == 0 || strcmp(cls, "NSMutableArray") == 0) {
        return QS_HOST_ARRAY;
    }
    if (strcmp(cls, "NSDictionary") == 0 ||
        strcmp(cls, "NSMutableDictionary") == 0) {
        return QS_HOST_DICT;
    }
    if (strcmp(cls, "NSData") == 0 || strcmp(cls, "NSMutableData") == 0) {
        return QS_HOST_DATA;
    }
    if (strcmp(cls, "NSURL") == 0) {
        return QS_HOST_URL;
    }
    if (strcmp(cls, "NSUUID") == 0 || strcmp(cls, "CFUUID") == 0) {
        return QS_HOST_UUID;
    }
    if (strcmp(cls, "NSRunLoop") == 0) {
        return QS_HOST_RUNLOOP;
    }
    if (strcmp(cls, "SCNetworkReachability") == 0) {
        return QS_HOST_REACH;
    }
    if (strcmp(cls, "UIApplication") == 0) {
        return QS_HOST_APPLICATION;
    }
    if (strcmp(cls, "UIDevice") == 0) {
        return QS_HOST_DEVICE;
    }
    if (strcmp(cls, "UIScreen") == 0) {
        return QS_HOST_SCREEN;
    }
    if (is_ui_view_class(cls)) {
        return QS_HOST_VIEW;
    }
    if (strcmp(cls, "CALayer") == 0 || strcmp(cls, "CAEAGLLayer") == 0) {
        return QS_HOST_LAYER;
    }
    if (strcmp(cls, "NSBundle") == 0) {
        return QS_HOST_BUNDLE;
    }
    if (strcmp(cls, "NSNumber") == 0) {
        return QS_HOST_NUMBER;
    }
    if (strcmp(cls, "NSFileManager") == 0) {
        return QS_HOST_FILEMANAGER;
    }
    if (strcmp(cls, "NSTimer") == 0 || strcmp(cls, "CADisplayLink") == 0) {
        return QS_HOST_TIMER;
    }
    if (strcmp(cls, "EAGLContext") == 0) {
        return QS_HOST_CONTEXT;
    }
    if (strcmp(cls, "UITouch") == 0) {
        return QS_HOST_TOUCH;
    }
    if (strcmp(cls, "UIEvent") == 0) {
        return QS_HOST_EVENT;
    }
    return QS_HOST_GENERIC;
}

QsHostObject *qs_foundation_ensure_host(QsFoundation *f, uint32_t obj,
                                        const char *cls_name) {
    QsHostObject *existing;
    QsHostObject *p;
    uint32_t cap;
    if (f == NULL || obj == 0u) {
        return NULL;
    }
    existing = (QsHostObject *)qs_foundation_find_host(f, obj);
    if (existing != NULL) {
        return existing;
    }
    if (f->object_count >= 65536u) {
        return NULL;
    }
    if (f->object_count == f->object_cap) {
        cap = f->object_cap == 0u ? 64u : f->object_cap * 2u;
        p = (QsHostObject *)realloc(f->objects,
                                    (size_t)cap * sizeof *p);
        if (p == NULL) {
            return NULL;
        }
        f->objects = p;
        f->object_cap = cap;
    }
    p = &f->objects[f->object_count++];
    memset(p, 0, sizeof *p);
    p->obj = obj;
    snprintf(p->cls, sizeof p->cls, "%s",
             cls_name != NULL ? cls_name : "NSObject");
    p->kind = kind_for_class(p->cls);
    p->flag = 1;
    p->alpha = 1.0f;
    p->user_interaction = 1;
    if (p->kind == QS_HOST_VIEW) {
        p->frame_w = 480.0f;
        p->frame_h = 320.0f;
    }
    return p;
}

static void mark_layout(QsFoundation *f, uint32_t obj) {
    uint32_t i;
    if (f == NULL || obj == 0u) {
        return;
    }
    for (i = 0u; i < f->layout_count; i++) {
        if (f->layout_pending[i] == obj) {
            return;
        }
    }
    if (f->layout_count < (uint32_t)(sizeof f->layout_pending /
                                     sizeof f->layout_pending[0])) {
        f->layout_pending[f->layout_count++] = obj;
    }
}

static uint32_t host_alloc_object(QsFoundation *f, const char *cls_name) {
    int idx;
    int err = 0;
    uint32_t obj;
    QsHostObject *entry;
    if (f == NULL || f->heap == NULL || cls_name == NULL) {
        return 0u;
    }
    idx = qs_objc_find_class_by_name(f->reg, cls_name);
    if (idx < 0) {
        if (qs_objc_ensure_host_class(f->reg, f->mem, f->heap, cls_name) !=
            QS_OK) {
            return 0u;
        }
        idx = qs_objc_find_class_by_name(f->reg, cls_name);
    }
    if (idx < 0) {
        return 0u;
    }
    {
        const QsObjcClass *cls = qs_objc_class_at(f->reg, (uint32_t)idx);
        obj = qs_heap_alloc(f->heap, 0x40u, 8u, &err);
        if (obj == 0u || cls == NULL || cls->class_va == 0u) {
            return 0u;
        }
        if (qs_mem_write32(f->mem, obj, cls->class_va) != QS_OK) {
            return 0u;
        }
    }
    entry = qs_foundation_ensure_host(f, obj, cls_name);
    if (entry == NULL) {
        return 0u;
    }
    return obj;
}

uint32_t qs_foundation_make_view(QsFoundation *f, const char *cls_name,
                                 uint32_t parent, float x, float y, float w,
                                 float h) {
    uint32_t obj;
    QsHostObject *e;
    QsHostObject *pe;
    if (f == NULL || cls_name == NULL) {
        return 0u;
    }
    obj = host_alloc_object(f, cls_name);
    if (obj == 0u) {
        return 0u;
    }
    e = qs_foundation_ensure_host(f, obj, cls_name);
    if (e == NULL) {
        return 0u;
    }
    e->kind = QS_HOST_VIEW;
    e->frame_x = x;
    e->frame_y = y;
    e->frame_w = w;
    e->frame_h = h;
    e->parent = parent;
    if (parent != 0u) {
        pe = qs_foundation_ensure_host(f, parent, "UIView");
        if (pe != NULL) {
            (void)items_push(pe, obj);
        }
    }
    return obj;
}

static uint32_t hit_test_local(const QsFoundation *f, uint32_t view, float x,
                               float y) {
    const QsHostObject *e = qs_foundation_find_host(f, view);
    uint32_t i;
    if (e == NULL || e->hidden || !e->user_interaction) {
        return 0u;
    }
    if (x < 0.0f || y < 0.0f || x >= e->frame_w || y >= e->frame_h) {
        return 0u;
    }
    for (i = e->item_count; i > 0u; i--) {
        uint32_t child = e->items[i - 1u];
        const QsHostObject *ce = qs_foundation_find_host(f, child);
        uint32_t hit;
        if (ce == NULL || ce->hidden || !ce->user_interaction) {
            continue;
        }
        hit = hit_test_local(f, child, x - ce->frame_x, y - ce->frame_y);
        if (hit != 0u) {
            return hit;
        }
    }
    return view;
}

static void attach_root_view_to_window(QsFoundation *f, uint32_t window_obj,
                                       uint32_t root_vc) {
    const QsHostObject *re;
    QsHostObject *we;
    QsHostObject *ve;
    uint32_t view;
    uint32_t i;
    int present = 0;
    if (f == NULL || window_obj == 0u || root_vc == 0u) {
        return;
    }
    re = qs_foundation_find_host(f, root_vc);
    view = re != NULL ? re->view_obj : 0u;
    if (view == 0u) {
        return;
    }
    we = qs_foundation_ensure_host(f, window_obj, "UIWindow");
    if (we == NULL) {
        return;
    }
    for (i = 0u; i < we->item_count; i++) {
        if (we->items[i] == view) {
            present = 1;
            break;
        }
    }
    if (!present) {
        (void)items_push(we, view);
    }
    ve = qs_foundation_ensure_host(f, view, "UIView");
    if (ve != NULL) {
        ve->parent = window_obj;
        ve->window_obj = window_obj;
    }
    mark_layout(f, view);
}

int qs_foundation_hit_test(const QsFoundation *f, uint32_t root, float x,
                           float y, uint32_t *hit_out) {
    const QsHostObject *e;
    if (hit_out != NULL) {
        *hit_out = 0u;
    }
    if (f == NULL || hit_out == NULL) {
        return QS_ERR_ARG;
    }
    e = qs_foundation_find_host(f, root);
    if (e == NULL || e->kind != QS_HOST_VIEW) {
        return QS_OK;
    }
    *hit_out = hit_test_local(f, root, x - e->frame_x, y - e->frame_y);
    return QS_OK;
}

static uint32_t uikit_touch_phase(uint32_t phase) {
    /* Internal dispatch phases 0/1/2/3 map to UIKit's UITouchPhase values:
     * Began=0, Moved=1, Ended=3 (Stationary=2 is skipped), Cancelled=4. */
    if (phase <= 1u) {
        return phase;
    }
    return phase == 2u ? 3u : 4u;
}

uint32_t qs_foundation_make_touch(QsFoundation *f, float x, float y,
                                  uint32_t phase, uint32_t view) {
    uint32_t obj;
    QsHostObject *e;
    if (f == NULL) {
        return 0u;
    }
    obj = host_alloc_object(f, "UITouch");
    if (obj == 0u) {
        return 0u;
    }
    e = qs_foundation_ensure_host(f, obj, "UITouch");
    if (e == NULL) {
        return 0u;
    }
    e->kind = QS_HOST_TOUCH;
    e->touch_x = x;
    e->touch_y = y;
    e->touch_prev_x = x;
    e->touch_prev_y = y;
    e->touch_phase = uikit_touch_phase(phase);
    e->view_obj = view;
    e->scalar = phase;
    return obj;
}

uint32_t qs_foundation_make_event(QsFoundation *f, uint32_t touch) {
    uint32_t obj;
    QsHostObject *e;
    if (f == NULL) {
        return 0u;
    }
    obj = host_alloc_object(f, "UIEvent");
    if (obj == 0u) {
        return 0u;
    }
    e = qs_foundation_ensure_host(f, obj, "UIEvent");
    if (e == NULL) {
        return 0u;
    }
    e->kind = QS_HOST_EVENT;
    if (touch != 0u) {
        (void)items_push(e, touch);
    }
    return obj;
}

static uint32_t make_shadow_string(QsFoundation *f, const uint8_t *data,
                                   uint32_t len) {
    uint32_t obj = host_alloc_object(f, "NSString");
    QsHostObject *entry;
    if (obj == 0u) {
        return 0u;
    }
    entry = qs_foundation_ensure_host(f, obj, "NSString");
    if (entry == NULL) {
        return 0u;
    }
    entry->kind = QS_HOST_STRING;
    (void)set_object_bytes(entry, data, len);
    return obj;
}

static uint32_t make_string(QsFoundation *f, const char *text) {
    return make_shadow_string(f, (const uint8_t *)(text != NULL ? text : ""),
                              (uint32_t)strlen(text != NULL ? text : ""));
}

uint32_t qs_foundation_make_nsstring_len(QsFoundation *f, const uint8_t *data,
                                         uint32_t len) {
    if (f == NULL) {
        return 0u;
    }
    return make_shadow_string(f, data, len);
}

uint32_t qs_foundation_make_nsstring(QsFoundation *f, const char *text) {
    return make_string(f, text);
}

static uint32_t make_array(QsFoundation *f, const uint32_t *items,
                           uint32_t count) {
    uint32_t obj = host_alloc_object(f, "NSArray");
    QsHostObject *entry;
    if (obj == 0u) {
        return 0u;
    }
    entry = qs_foundation_ensure_host(f, obj, "NSArray");
    if (entry == NULL) {
        return 0u;
    }
    entry->kind = QS_HOST_ARRAY;
    if (count > 0u && items != NULL) {
        if (items_reserve(entry, count) != QS_OK) {
            return 0u;
        }
        memcpy(entry->items, items, (size_t)count * sizeof *items);
        entry->item_count = count;
    }
    return obj;
}

static uint32_t make_data(QsFoundation *f, const uint8_t *data, uint32_t len) {
    uint32_t obj = host_alloc_object(f, "NSData");
    QsHostObject *entry;
    if (obj == 0u) {
        return 0u;
    }
    entry = qs_foundation_ensure_host(f, obj, "NSData");
    if (entry == NULL) {
        return 0u;
    }
    entry->kind = QS_HOST_DATA;
    (void)set_object_bytes(entry, data, len);
    return obj;
}

static uint32_t make_number(QsFoundation *f, uint64_t scalar) {
    uint32_t obj = host_alloc_object(f, "NSNumber");
    QsHostObject *entry;
    if (obj == 0u) {
        return 0u;
    }
    entry = qs_foundation_ensure_host(f, obj, "NSNumber");
    if (entry == NULL) {
        return 0u;
    }
    entry->kind = QS_HOST_NUMBER;
    entry->scalar = scalar;
    return obj;
}

static uint32_t host_cstring(QsFoundation *f, QsHostObject *entry) {
    int err = 0;
    if (f == NULL || entry == NULL || f->heap == NULL) {
        return 0u;
    }
    if (entry->c_buffer == 0u) {
        entry->c_buffer =
            qs_heap_alloc(f->heap, entry->len + 1u, 1u, &err);
        if (entry->c_buffer == 0u) {
            return 0u;
        }
        if (entry->len > 0u &&
            qs_mem_write(f->mem, entry->c_buffer,
                         entry->bytes != NULL ? entry->bytes
                                              : (const uint8_t *)"",
                         entry->len) != QS_OK) {
            return 0u;
        }
        if (qs_mem_write8(f->mem, entry->c_buffer + entry->len, 0u) !=
            QS_OK) {
            return 0u;
        }
    }
    return entry->c_buffer;
}

static int ret_u32(QsObjcHostCall *call, uint32_t value) {
    call->handled = 1;
    call->cpu->r[0] = value;
    return QS_OK;
}

static int ret_f32(QsObjcHostCall *call, float value) {
    return ret_u32(call, bits_from_f32(value));
}

static int ret_u64(QsObjcHostCall *call, uint64_t value) {
    call->cpu->r[0] = (uint32_t)(value & 0xFFFFFFFFu);
    call->cpu->r[1] = (uint32_t)(value >> 32);
    call->handled = 1;
    return QS_OK;
}

static int ret_f64(QsObjcHostCall *call, double value) {
    uint64_t bits;
    memcpy(&bits, &value, sizeof bits);
    call->cpu->r[0] = (uint32_t)(bits & 0xFFFFFFFFu);
    call->cpu->r[1] = (uint32_t)(bits >> 32);
    call->handled = 1;
    return QS_OK;
}

static int ret_string_buf(QsObjcHostCall *call, QsFoundation *f,
                          const char *text) {
    return ret_u32(call, make_string(f, text));
}

static int write_stret_rect(QsObjcHostCall *call, QsFoundation *f, float x,
                            float y, float w, float h) {
    uint32_t dest = call->cpu->r[0];
    if (call->kind == QS_OBJC_MSG_SEND_STRET && dest != 0u) {
        put_f32(f, dest, x);
        put_f32(f, dest + 4u, y);
        put_f32(f, dest + 8u, w);
        put_f32(f, dest + 12u, h);
        call->handled = 1;
        return QS_OK;
    }
    return QS_ERR_NOT_FOUND;
}

static int write_stret_point(QsObjcHostCall *call, QsFoundation *f, float x,
                             float y) {
    uint32_t dest = call->cpu->r[0];
    if (call->kind == QS_OBJC_MSG_SEND_STRET && dest != 0u) {
        put_f32(f, dest, x);
        put_f32(f, dest + 4u, y);
        call->handled = 1;
        return QS_OK;
    }
    return QS_ERR_NOT_FOUND;
}

static void read_arg_rect(QsObjcHostCall *call, QsFoundation *f, float *x,
                          float *y, float *w, float *h) {
    uint32_t sp = call->cpu->r[13];
    uint32_t w0 = 0u, w1 = 0u, w2 = 0u;
    (void)qs_mem_read32(f->mem, sp, &w0);
    (void)qs_mem_read32(f->mem, sp + 4u, &w1);
    (void)qs_mem_read32(f->mem, sp + 8u, &w2);
    if (call->kind == QS_OBJC_MSG_SEND_STRET) {
        *x = f32_from_bits(call->cpu->r[3]);
        *y = f32_from_bits(w0);
        *w = f32_from_bits(w1);
        *h = f32_from_bits(w2);
    } else {
        *x = f32_from_bits(call->cpu->r[2]);
        *y = f32_from_bits(call->cpu->r[3]);
        *w = f32_from_bits(w0);
        *h = f32_from_bits(w1);
    }
}

static void read_arg_point(QsObjcHostCall *call, QsFoundation *f, float *x,
                           float *y) {
    if (call->kind == QS_OBJC_MSG_SEND_STRET) {
        uint32_t w0 = 0u;
        (void)qs_mem_read32(f->mem, call->cpu->r[13], &w0);
        *x = f32_from_bits(call->cpu->r[3]);
        *y = f32_from_bits(w0);
    } else {
        *x = f32_from_bits(call->cpu->r[2]);
        *y = f32_from_bits(call->cpu->r[3]);
    }
}

/* Path helpers on C strings. */
static const char *path_last_component(const char *path) {
    const char *slash;
    if (path == NULL) {
        return "";
    }
    slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static void path_dirname(const char *path, char *out, uint32_t cap) {
    const char *slash;
    size_t n;
    if (cap == 0u) {
        return;
    }
    slash = path != NULL ? strrchr(path, '/') : NULL;
    if (slash == NULL) {
        out[0] = '\0';
        return;
    }
    n = (size_t)(slash - path);
    if (n == 0u) {
        snprintf(out, cap, "/");
        return;
    }
    if (n >= cap) {
        n = cap - 1u;
    }
    memcpy(out, path, n);
    out[n] = '\0';
}

static void strip_extension(const char *name, char *out, uint32_t cap) {
    const char *dot = strrchr(name, '.');
    size_t n;
    if (cap == 0u) {
        return;
    }
    if (dot == NULL || dot == name) {
        snprintf(out, cap, "%s", name);
        return;
    }
    n = (size_t)(dot - name);
    if (n >= cap) {
        n = cap - 1u;
    }
    memcpy(out, name, n);
    out[n] = '\0';
}

static void path_extension(const char *path, char *out, uint32_t cap) {
    const char *name = path_last_component(path);
    const char *dot = strrchr(name, '.');
    if (cap == 0u) {
        return;
    }
    if (dot == NULL || dot == name) {
        out[0] = '\0';
        return;
    }
    snprintf(out, cap, "%s", dot + 1);
}

static uint32_t join_path(QsFoundation *f, const char *base,
                          const char *component, int is_extension) {
    char joined[QS_VFS_PATH_MAX];
    size_t blen, clen;
    if (base == NULL) {
        base = "";
    }
    if (component == NULL) {
        component = "";
    }
    blen = strlen(base);
    clen = strlen(component);
    if (is_extension) {
        if (clen == 0u) {
            snprintf(joined, sizeof joined, "%s", base);
        } else {
            snprintf(joined, sizeof joined, "%s%s%s", base,
                     blen > 0u && base[blen - 1u] == '.' ? "" : ".",
                     component);
        }
    } else {
        while (clen > 0u && component[0] == '/') {
            component++;
            clen--;
        }
        if (blen > 0u && base[blen - 1u] == '/') {
            snprintf(joined, sizeof joined, "%s%.*s", base, (int)clen,
                     component);
        } else {
            snprintf(joined, sizeof joined, "%s/%.*s", base, (int)clen,
                     component);
        }
    }
    return make_string(f, joined);
}

/* Defaults key/value helpers. */
static int defaults_find(QsFoundation *f, const char *key) {
    uint32_t i;
    for (i = 0u; i < f->default_count; i++) {
        if (strcmp(f->defaults[i].key, key) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void defaults_set(QsFoundation *f, const char *key, uint32_t value) {
    int idx = defaults_find(f, key);
    if (idx >= 0) {
        f->defaults[idx].value = value;
        return;
    }
    if (f->default_count >= 4096u) {
        return;
    }
    if (f->default_count == f->default_cap) {
        uint32_t cap = f->default_cap == 0u ? 16u : f->default_cap * 2u;
        QsDefaultsEntry *p =
            (QsDefaultsEntry *)realloc(f->defaults, (size_t)cap * sizeof *p);
        if (p == NULL) {
            return;
        }
        f->defaults = p;
        f->default_cap = cap;
    }
    f->defaults[f->default_count].key = (char *)malloc(strlen(key) + 1u);
    if (f->defaults[f->default_count].key == NULL) {
        return;
    }
    strcpy(f->defaults[f->default_count].key, key);
    f->defaults[f->default_count].value = value;
    f->default_count++;
}

static uint32_t defaults_get(QsFoundation *f, const char *key) {
    int idx = defaults_find(f, key);
    return idx >= 0 ? f->defaults[(uint32_t)idx].value : 0u;
}

/* Shared host objects. */
static uint32_t shared_object(QsFoundation *f, uint32_t *slot,
                              const char *cls_name) {
    if (*slot != 0u) {
        return *slot;
    }
    *slot = host_alloc_object(f, cls_name);
    return *slot;
}

static uint32_t bundle_string(QsFoundation *f, const char *suffix) {
    char path[QS_VFS_PATH_MAX];
    if (suffix != NULL && suffix[0] != '\0') {
        snprintf(path, sizeof path, "%s%s%s", QS_VFS_BUNDLE_PREFIX,
                 suffix[0] == '/' ? "" : "/", suffix);
    } else {
        snprintf(path, sizeof path, "%s", QS_VFS_BUNDLE_PREFIX);
    }
    return make_string(f, path);
}

/* List callback collecting guest strings into a host NSArray. */
typedef struct ArrayCollect {
    QsFoundation *f;
    uint32_t *items;
    uint32_t count;
    uint32_t cap;
    int oom;
} ArrayCollect;

static int array_collect_cb(void *user, const char *name, uint32_t name_len,
                            int is_dir) {
    ArrayCollect *ac = (ArrayCollect *)user;
    (void)is_dir;
    if (ac->count >= 4096u) {
        return 1;
    }
    if (ac->count == ac->cap) {
        uint32_t cap = ac->cap == 0u ? 8u : ac->cap * 2u;
        uint32_t *p = (uint32_t *)realloc(ac->items, (size_t)cap * sizeof *p);
        if (p == NULL) {
            ac->oom = 1;
            return 1;
        }
        ac->items = p;
        ac->cap = cap;
    }
    ac->items[ac->count++] =
        qs_foundation_make_nsstring_len(ac->f, (const uint8_t *)name, name_len);
    return 0;
}

/* --------------------------------------------------------- host fallback */

static const QsObjcClass *fallback_class(const QsObjcRegistry *reg, int idx) {
    const QsObjcClass *cls;
    uint32_t depth = 0;
    if (reg == NULL || idx < 0) {
        return NULL;
    }
    cls = qs_objc_class_at((QsObjcRegistry *)reg, (uint32_t)idx);
    while (cls != NULL && !cls->is_host && depth++ < 64u) {
        if (cls->super_index < 0) {
            return cls;
        }
        cls = qs_objc_class_at((QsObjcRegistry *)reg,
                               (uint32_t)cls->super_index);
    }
    return cls;
}

static const char *call_arg_str(QsFoundation *f, QsObjcHostCall *call,
                                int index, char *buf, uint32_t cap) {
    uint32_t addr = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind,
                                       index);
    if (qs_foundation_read_string(f, addr, buf, cap) != QS_OK) {
        buf[0] = '\0';
    }
    return buf;
}

static int handle_string(QsFoundation *f, QsObjcHostCall *call, int is_class) {
    const char *sel = call->selector;
    QsHostObject *entry;
    const uint8_t *data = NULL;
    uint32_t len = 0;
    char a[512], b[512];
    if (is_class) {
        if (strcmp(sel, "string") == 0) {
            return ret_string_buf(call, f, "");
        }
        if (strcmp(sel, "defaultCStringEncoding") == 0) {
            return ret_u32(call, 4u);
        }
        if (strcmp(sel, "stringWithString:") == 0 ||
            strcmp(sel, "stringWithUTF8String:") == 0 ||
            strcmp(sel, "stringWithCString:encoding:") == 0 ||
            strcmp(sel, "stringWithCString:") == 0 ||
            strcmp(sel, "stringWithFormat:") == 0) {
            uint32_t a0 = qs_objc_bridge_arg(call->bridge, call->cpu,
                                             call->kind, 0);
            char tmp[1025];
            if (extract_bytes(f, a0, &data, &len) != QS_OK) {
                if (guest_cstr(f, a0, tmp, sizeof tmp) != QS_OK) {
                    tmp[0] = '\0';
                }
                return ret_string_buf(call, f, tmp);
            }
            return ret_u32(call, make_shadow_string(f, data, len));
        }
        if (strcmp(sel, "stringWithContentsOfFile:encoding:error:") == 0 ||
            strcmp(sel, "stringWithContentsOfFile:usedEncoding:error:") == 0 ||
            strcmp(sel, "stringWithContentsOfFile:") == 0) {
            char path[QS_VFS_PATH_MAX];
            uint8_t *fdata = NULL;
            uint32_t fsize = 0;
            int with_err = strcmp(sel, "stringWithContentsOfFile:") != 0;
            if (with_err) {
                uint32_t errp = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                   call->kind, 2);
                if (strcmp(sel,
                           "stringWithContentsOfFile:usedEncoding:error:") == 0) {
                    uint32_t usedp = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                        call->kind, 1);
                    if (usedp != 0u) {
                        put_u32(f, usedp, 0u);
                    }
                }
                if (errp != 0u) {
                    put_u32(f, errp, 0u);
                }
            }
            if (call_arg_str(f, call, 0, path, sizeof path) != NULL &&
                path[0] != '\0' &&
                qs_vfs_read(f->vfs, path, &fdata, &fsize) == QS_OK &&
                fsize <= QS_STR_MAX_BYTES) {
                uint32_t obj = make_shadow_string(f, fdata, fsize);
                free(fdata);
                return ret_u32(call, obj);
            }
            free(fdata);
            return ret_u32(call, 0u);
        }
        if (strcmp(sel, "pathWithComponents:") == 0) {
            uint32_t arr = qs_objc_bridge_arg(call->bridge, call->cpu,
                                              call->kind, 0);
            const QsHostObject *o = qs_foundation_find_host(f, arr);
            char out[QS_VFS_PATH_MAX];
            uint32_t i;
            size_t used = 0u;
            out[0] = '\0';
            if (o != NULL && o->kind == QS_HOST_ARRAY) {
                for (i = 0u; i < o->item_count; i++) {
                    char comp[256];
                    if (qs_foundation_read_string(f, o->items[i], comp,
                                                  sizeof comp) != QS_OK) {
                        comp[0] = '\0';
                    }
                    if (i == 0u && comp[0] == '/') {
                        used = (size_t)snprintf(out, sizeof out, "/");
                        while (comp[0] == '/') {
                            memmove(comp, comp + 1, strlen(comp));
                        }
                    } else if (i > 0u && used > 0u && out[used - 1u] != '/') {
                        used += (size_t)snprintf(out + used,
                                                 sizeof out - used, "/");
                    }
                    used += (size_t)snprintf(out + used, sizeof out - used,
                                             "%s", comp);
                    if (used >= sizeof out) {
                        break;
                    }
                }
            }
            return ret_string_buf(call, f, out);
        }
        return QS_ERR_NOT_FOUND;
    }
    /* Instance methods. */
    entry = qs_foundation_ensure_host(f, call->receiver,
                                      call->cls != NULL ? "NSString"
                                                        : "NSString");
    if (entry == NULL) {
        return QS_ERR_NOMEM;
    }
    entry->kind = QS_HOST_STRING;
    entry->bytes = entry->bytes != NULL ? entry->bytes : (uint8_t *)calloc(1, 1);
    if (entry->bytes == NULL) {
        return QS_ERR_NOMEM;
    }
    if (strcmp(sel, "init") == 0) {
        return ret_u32(call, call->receiver);
    }
    if (strcmp(sel, "initWithContentsOfFile:encoding:error:") == 0 ||
        strcmp(sel, "initWithContentsOfFile:usedEncoding:error:") == 0 ||
        strcmp(sel, "initWithContentsOfFile:") == 0) {
        char path[QS_VFS_PATH_MAX];
        uint8_t *fdata = NULL;
        uint32_t fsize = 0;
        if (strcmp(sel, "initWithContentsOfFile:") != 0) {
            uint32_t errp = qs_objc_bridge_arg(call->bridge, call->cpu,
                                               call->kind, 2);
            if (strcmp(sel, "initWithContentsOfFile:usedEncoding:error:") ==
                0) {
                uint32_t usedp = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                    call->kind, 1);
                if (usedp != 0u) {
                    put_u32(f, usedp, 0u);
                }
            }
            if (errp != 0u) {
                put_u32(f, errp, 0u);
            }
        }
        if (call_arg_str(f, call, 0, path, sizeof path) != NULL &&
            path[0] != '\0' &&
            qs_vfs_read(f->vfs, path, &fdata, &fsize) == QS_OK &&
            fsize <= QS_STR_MAX_BYTES) {
            (void)set_object_bytes(entry, fdata, fsize);
            free(fdata);
            return ret_u32(call, call->receiver);
        }
        free(fdata);
        return ret_u32(call, 0u);
    }
    if (strcmp(sel, "initWithString:") == 0 ||
        strcmp(sel, "initWithUTF8String:") == 0 ||
        strcmp(sel, "initWithCString:encoding:") == 0 ||
        strcmp(sel, "initWithCString:") == 0) {
        char tmp[1025];
        if (call_arg_str(f, call, 0, tmp, sizeof tmp) != NULL) {
            (void)set_object_bytes(entry, (const uint8_t *)tmp,
                                   (uint32_t)strlen(tmp));
        }
        return ret_u32(call, call->receiver);
    }
    if (strcmp(sel, "UTF8String") == 0 ||
        strcmp(sel, "fileSystemRepresentation") == 0 ||
        strcmp(sel, "cString") == 0 ||
        strcmp(sel, "cStringUsingEncoding:") == 0) {
        return ret_u32(call, host_cstring(f, entry));
    }
    if (strcmp(sel, "getCString:maxLength:encoding:") == 0 ||
        strcmp(sel, "getCString:maxLength:") == 0) {
        uint32_t buf = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind,
                                          0);
        uint32_t maxlen = qs_objc_bridge_arg(call->bridge, call->cpu,
                                             call->kind, 1);
        if (buf == 0u || maxlen < entry->len + 1u) {
            return ret_u32(call, 0u);
        }
        if (entry->len > 0u &&
            qs_mem_write(f->mem, buf, entry->bytes, entry->len) != QS_OK) {
            return ret_u32(call, 0u);
        }
        (void)qs_mem_write8(f->mem, buf + entry->len, 0u);
        return ret_u32(call, 1u);
    }
    if (strcmp(sel, "length") == 0 ||
        strcmp(sel, "lengthOfBytesUsingEncoding:") == 0) {
        return ret_u32(call, entry->len);
    }
    if (strcmp(sel, "dataUsingEncoding:") == 0) {
        return ret_u32(call, make_data(f, entry->bytes, entry->len));
    }
    if (strcmp(sel, "writeToFile:atomically:encoding:error:") == 0 ||
        strcmp(sel, "writeToFile:atomically:") == 0) {
        char path[QS_VFS_PATH_MAX];
        uint32_t errp;
        int st;
        if (call_arg_str(f, call, 0, path, sizeof path) == NULL ||
            path[0] == '\0') {
            return ret_u32(call, 0u);
        }
        errp = strcmp(sel, "writeToFile:atomically:") == 0
                   ? 0u
                   : qs_objc_bridge_arg(call->bridge, call->cpu, call->kind,
                                        3u);
        st = qs_vfs_mem_write(f->vfs, path,
                              entry->bytes != NULL
                                  ? entry->bytes
                                  : (const uint8_t *)"",
                              entry->len);
        if (errp != 0u) {
            put_u32(f, errp, 0u);
        }
        return ret_u32(call, st == QS_OK ? 1u : 0u);
    }
    if (strcmp(sel, "stringByReplacingOccurrencesOfString:withString:") == 0) {
        const char *s = (const char *)(entry->bytes != NULL ? entry->bytes : (const uint8_t *)"");
        uint32_t slen = entry->len;
        uint32_t tlen, rlen, count = 0u, outlen, pos = 0u, i;
        uint8_t *out;
        call_arg_str(f, call, 0, a, sizeof a);
        call_arg_str(f, call, 1, b, sizeof b);
        tlen = (uint32_t)strlen(a);
        rlen = (uint32_t)strlen(b);
        if (tlen == 0u) {
            return ret_u32(call, make_shadow_string(f, entry->bytes, entry->len));
        }
        for (i = 0u; i + tlen <= slen; ) {
            if (memcmp(s + i, a, tlen) == 0) { count++; i += tlen; }
            else { i++; }
        }
        if (rlen >= tlen) {
            uint64_t grow = (uint64_t)count * (uint64_t)(rlen - tlen);
            if ((uint64_t)slen + grow > 0x01000000u) {
                return ret_u32(call, make_shadow_string(f, entry->bytes, entry->len));
            }
            outlen = slen + (uint32_t)grow;
        } else {
            outlen = slen - count * (tlen - rlen);
        }
        out = (uint8_t *)malloc(outlen > 0u ? outlen : 1u);
        if (out == NULL) {
            return ret_u32(call, make_shadow_string(f, entry->bytes, entry->len));
        }
        for (i = 0u; i < slen; ) {
            if (i + tlen <= slen && memcmp(s + i, a, tlen) == 0) {
                if (rlen > 0u) { memcpy(out + pos, b, rlen); pos += rlen; }
                i += tlen;
            } else if (pos < outlen) {
                out[pos++] = (uint8_t)s[i++];
            } else {
                i++;
            }
        }
        {
            uint32_t obj = make_shadow_string(f, out, pos);
            free(out);
            return ret_u32(call, obj);
        }
    }
    if (strcmp(sel, "isEqualToString:") == 0 || strcmp(sel, "isEqual:") == 0) {
        uint32_t other = qs_objc_bridge_arg(call->bridge, call->cpu,
                                            call->kind, 0);
        if (extract_bytes(f, other, &data, &len) != QS_OK) {
            return ret_u32(call, 0u);
        }
        return ret_u32(call,
                       len == entry->len &&
                               (len == 0u ||
                                memcmp(data, entry->bytes, len) == 0));
    }
    if (strcmp(sel, "compare:") == 0 ||
        strcmp(sel, "compare:options:") == 0) {
        uint32_t other = qs_objc_bridge_arg(call->bridge, call->cpu,
                                            call->kind, 0);
        char tmp[1025];
        tmp[0] = '\0';
        if (call_arg_str(f, call, 0, tmp, sizeof tmp) != NULL) {
            (void)other;
        }
        if (strcmp(sel, "compare:options:") == 0) {
            return ret_u32(call, (uint32_t)(int32_t)strcmp(
                                      (const char *)(entry->bytes != NULL
                                                         ? (const char *)entry->bytes
                                                         : ""),
                                      tmp));
        }
        return ret_u32(call, (uint32_t)(int32_t)strcmp(
                                  (const char *)(entry->bytes != NULL
                                                     ? (const char *)entry->bytes
                                                     : ""),
                                  tmp));
    }
    if (strcmp(sel, "hasPrefix:") == 0 ||
        strcmp(sel, "hasSuffix:") == 0) {
        const char *s = (const char *)(entry->bytes != NULL
                                           ? (const char *)entry->bytes
                                           : "");
        size_t slen = strlen(s), plen;
        call_arg_str(f, call, 0, a, sizeof a);
        plen = strlen(a);
        if (plen > slen) {
            return ret_u32(call, 0u);
        }
        return ret_u32(call, strcmp(sel, "hasPrefix:") == 0
                                 ? memcmp(s, a, plen) == 0
                                 : memcmp(s + slen - plen, a, plen) == 0);
    }
    if (strcmp(sel, "lastPathComponent") == 0) {
        ret_string_buf(call, f,
                       path_last_component(
                           (const char *)(entry->bytes != NULL
                                              ? (const char *)entry->bytes
                                              : "")));
        return QS_OK;
    }
    if (strcmp(sel, "pathExtension") == 0) {
        path_extension((const char *)(entry->bytes != NULL
                                          ? (const char *)entry->bytes
                                          : ""),
                       a, sizeof a);
        return ret_string_buf(call, f, a);
    }
    if (strcmp(sel, "stringByDeletingLastPathComponent") == 0) {
        path_dirname((const char *)(entry->bytes != NULL
                                        ? (const char *)entry->bytes
                                        : ""),
                     a, sizeof a);
        return ret_string_buf(call, f, a);
    }
    if (strcmp(sel, "stringByDeletingPathExtension") == 0) {
        strip_extension((const char *)(entry->bytes != NULL
                                           ? (const char *)entry->bytes
                                           : ""),
                        a, sizeof a);
        return ret_string_buf(call, f, a);
    }
    if (strcmp(sel, "stringByAppendingPathComponent:") == 0) {
        call_arg_str(f, call, 0, a, sizeof a);
        return ret_u32(call,
                       join_path(f,
                                 (const char *)(entry->bytes != NULL
                                                    ? (const char *)entry->bytes
                                                    : ""),
                                 a, 0));
    }
    if (strcmp(sel, "stringByAppendingPathExtension:") == 0) {
        call_arg_str(f, call, 0, a, sizeof a);
        return ret_u32(call,
                       join_path(f,
                                 (const char *)(entry->bytes != NULL
                                                    ? (const char *)entry->bytes
                                                    : ""),
                                 a, 1));
    }
    if (strcmp(sel, "stringByAppendingString:") == 0) {
        const char *s = (const char *)(entry->bytes != NULL
                                           ? (const char *)entry->bytes
                                           : "");
        call_arg_str(f, call, 0, a, sizeof a);
        snprintf(b, sizeof b, "%s%s", s, a);
        return ret_string_buf(call, f, b);
    }
    if (strcmp(sel, "componentsSeparatedByString:") == 0) {
        const char *s = (const char *)(entry->bytes != NULL
                                           ? (const char *)entry->bytes
                                           : "");
        uint32_t arr_items[64];
        uint32_t n = 0u;
        const char *p = s, *q;
        call_arg_str(f, call, 0, a, sizeof a);
        if (a[0] == '\0') {
            arr_items[n++] = make_string(f, s);
        } else {
            size_t sep = strlen(a);
            while (n < 64u) {
                q = strstr(p, a);
                if (q == NULL) {
                    arr_items[n++] =
                        make_shadow_string(f, (const uint8_t *)p,
                                           (uint32_t)strlen(p));
                    break;
                }
                arr_items[n++] = make_shadow_string(
                    f, (const uint8_t *)p, (uint32_t)(q - p));
                p = q + sep;
            }
        }
        return ret_u32(call, make_array(f, arr_items, n));
    }
    if (strcmp(sel, "lowercaseString") == 0 ||
        strcmp(sel, "uppercaseString") == 0) {
        uint32_t i;
        char tmp[256];
        if (entry->len + 1u <= sizeof tmp) {
            memcpy(tmp, entry->bytes, entry->len);
            tmp[entry->len] = '\0';
            for (i = 0u; i < entry->len; i++) {
                tmp[i] = (char)(sel[0] == 'l' ? tolower((unsigned char)tmp[i])
                                              : toupper((unsigned char)tmp[i]));
            }
            return ret_string_buf(call, f, tmp);
        }
        return ret_string_buf(call, f,
                              (const char *)(entry->bytes != NULL
                                                 ? (const char *)entry->bytes
                                                 : ""));
    }
    if (strcmp(sel, "intValue") == 0 || strcmp(sel, "integerValue") == 0) {
        const char *s = (const char *)(entry->bytes != NULL
                                           ? (const char *)entry->bytes
                                           : "");
        return ret_u32(call, (uint32_t)(int32_t)strtol(s, NULL, 10));
    }
    if (strcmp(sel, "floatValue") == 0) {
        const char *s = (const char *)(entry->bytes != NULL
                                           ? (const char *)entry->bytes
                                           : "");
        return ret_f32(call, strtof(s, NULL));
    }
    if (strcmp(sel, "doubleValue") == 0) {
        const char *s = (const char *)(entry->bytes != NULL
                                           ? (const char *)entry->bytes
                                           : "");
        return ret_f64(call, strtod(s, NULL));
    }
    if (strcmp(sel, "characterAtIndex:") == 0) {
        uint32_t idx = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind,
                                          0);
        return ret_u32(call, idx < entry->len ? entry->bytes[idx] : 0u);
    }
    if (strcmp(sel, "substringToIndex:") == 0) {
        uint32_t idx = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind,
                                          0);
        if (idx > entry->len) {
            idx = entry->len;
        }
        return ret_u32(call, make_shadow_string(f, entry->bytes, idx));
    }
    if (strcmp(sel, "substringFromIndex:") == 0) {
        uint32_t idx = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind,
                                          0);
        if (idx > entry->len) {
            idx = entry->len;
        }
        return ret_u32(call,
                       make_shadow_string(f, entry->bytes + idx,
                                          entry->len - idx));
    }
    if (strcmp(sel, "substringWithRange:") == 0) {
        uint32_t start = qs_objc_bridge_arg(call->bridge, call->cpu,
                                            call->kind, 0);
        uint32_t n = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind,
                                        1);
        if (start > entry->len) {
            start = entry->len;
        }
        if (n > entry->len - start) {
            n = entry->len - start;
        }
        return ret_u32(call,
                       make_shadow_string(f, entry->bytes + start, n));
    }
    if (strcmp(sel, "copy") == 0) {
        return ret_u32(call,
                       make_shadow_string(f, entry->bytes, entry->len));
    }
    if (strcmp(sel, "mutableCopy") == 0) {
        uint32_t obj = host_alloc_object(f, "NSMutableString");
        QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSMutableString");
        if (e != NULL) {
            e->kind = QS_HOST_STRING;
            (void)set_object_bytes(e, entry->bytes, entry->len);
        }
        return ret_u32(call, obj);
    }
    return QS_ERR_NOT_FOUND;
}

static int handle_array(QsFoundation *f, QsObjcHostCall *call, int is_class) {
    const char *sel = call->selector;
    QsHostObject *entry;
    uint32_t a0, a1;
    if (is_class) {
        if (strcmp(sel, "array") == 0 || strcmp(sel, "arrayWithObjects:") == 0 ||
            strcmp(sel, "arrayWithCapacity:") == 0) {
            return ret_u32(call, make_array(f, NULL, 0u));
        }
        if (strcmp(sel, "arrayWithObjects:count:") == 0) {
            uint32_t ptr = qs_objc_bridge_arg(call->bridge, call->cpu,
                                              call->kind, 0);
            uint32_t count = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                call->kind, 1);
            uint32_t *items = NULL;
            uint32_t i;
            if (count > 0x10000u) {
                count = 0x10000u;
            }
            if (ptr != 0u && count != 0u) {
                items = (uint32_t *)malloc((size_t)count * sizeof *items);
                if (items == NULL) {
                    return QS_ERR_NOMEM;
                }
                for (i = 0u; i < count; i++) {
                    if (qs_mem_read32(f->mem, ptr + 4u * i, &items[i]) !=
                        QS_OK) {
                        items[i] = 0u;
                    }
                }
            }
            {
                uint32_t obj = make_array(f, items, count);
                free(items);
                return ret_u32(call, obj);
            }
        }
        if (strcmp(sel, "arrayWithObject:") == 0) {
            uint32_t item = qs_objc_bridge_arg(call->bridge, call->cpu,
                                               call->kind, 0);
            return ret_u32(call, make_array(f, &item, 1u));
        }
        if (strcmp(sel, "arrayWithArray:") == 0) {
            const QsHostObject *src = qs_foundation_find_host(
                f, qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0));
            return ret_u32(call,
                           make_array(f, src != NULL ? src->items : NULL,
                                      src != NULL ? src->item_count : 0u));
        }
        return QS_ERR_NOT_FOUND;
    }
    entry = qs_foundation_ensure_host(f, call->receiver, "NSArray");
    if (entry == NULL) {
        return QS_ERR_NOMEM;
    }
    entry->kind = QS_HOST_ARRAY;
    if (strcmp(sel, "init") == 0) {
        return ret_u32(call, call->receiver);
    }
    if (strcmp(sel, "initWithArray:") == 0) {
        const QsHostObject *src = qs_foundation_find_host(
            f, qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0));
        if (src != NULL && src->kind == QS_HOST_ARRAY) {
            (void)items_reserve(entry, src->item_count);
            if (src->items != NULL) {
                memcpy(entry->items, src->items,
                       (size_t)src->item_count * sizeof *src->items);
            }
            entry->item_count = src->item_count;
        }
        return ret_u32(call, call->receiver);
    }
    if (strcmp(sel, "countByEnumeratingWithState:objects:count:") == 0) {
        uint32_t state_ptr = call->cpu->r[2];
        uint32_t stackbuf = call->cpu->r[3];
        uint32_t count_arg = 0u;
        uint32_t idx = 0u;
        uint32_t n = 0u;
        uint32_t i;
        (void)qs_mem_read32(f->mem, call->cpu->r[13], &count_arg);
        if (state_ptr != 0u) {
            (void)qs_mem_read32(f->mem, state_ptr, &idx);
        }
        if (getenv("QS_TRACE_TOUCH") != NULL) {
            fprintf(stderr,
                    "QS_ENUM recv=%08x kind=%d items=%u state=%08x idx=%u buf=%08x arg=%u\n",
                    (unsigned)call->receiver, (int)entry->kind,
                    (unsigned)entry->item_count, (unsigned)state_ptr,
                    (unsigned)idx, (unsigned)stackbuf, (unsigned)count_arg);
            fflush(stderr);
        }
        if (stackbuf == 0u || count_arg == 0u || idx >= entry->item_count) {
            return ret_u32(call, 0u);
        }
        n = entry->item_count - idx;
        if (n > count_arg) {
            n = count_arg;
        }
        for (i = 0u; i < n; i++) {
            (void)qs_mem_write32(f->mem, stackbuf + 4u * i, entry->items[idx + i]);
        }
        if (state_ptr != 0u) {
            (void)qs_mem_write32(f->mem, state_ptr, idx + n);
            (void)qs_mem_write32(f->mem, state_ptr + 4u, stackbuf);
            (void)qs_mem_write32(f->mem, state_ptr + 8u, state_ptr);
        }
        return ret_u32(call, n);
    }
    if (strcmp(sel, "count") == 0) {
        return ret_u32(call, entry->item_count);
    }
    if (strcmp(sel, "objectAtIndex:") == 0) {
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        return ret_u32(call, a0 < entry->item_count ? entry->items[a0] : 0u);
    }
    if (strcmp(sel, "firstObject") == 0) {
        return ret_u32(call, entry->item_count > 0u ? entry->items[0] : 0u);
    }
    if (strcmp(sel, "lastObject") == 0) {
        return ret_u32(call,
                       entry->item_count > 0u
                           ? entry->items[entry->item_count - 1u]
                           : 0u);
    }
    if (strcmp(sel, "containsObject:") == 0) {
        uint32_t i;
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        for (i = 0u; i < entry->item_count; i++) {
            if (entry->items[i] == a0) {
                return ret_u32(call, 1u);
            }
        }
        return ret_u32(call, 0u);
    }
    if (strcmp(sel, "indexOfObject:") == 0) {
        uint32_t i;
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        for (i = 0u; i < entry->item_count; i++) {
            if (entry->items[i] == a0) {
                return ret_u32(call, i);
            }
        }
        return ret_u32(call, 0xFFFFFFFFu);
    }
    if (strcmp(sel, "addObject:") == 0) {
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        (void)items_push(entry, a0);
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "insertObject:atIndex:") == 0) {
        uint32_t i;
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        a1 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 1);
        if (a1 > entry->item_count) {
            a1 = entry->item_count;
        }
        if (items_reserve(entry, entry->item_count + 1u) == QS_OK) {
            for (i = entry->item_count; i > a1; i--) {
                entry->items[i] = entry->items[i - 1u];
            }
            entry->items[a1] = a0;
            entry->item_count++;
        }
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "removeObjectAtIndex:") == 0) {
        uint32_t i;
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        if (a0 < entry->item_count) {
            for (i = a0; i + 1u < entry->item_count; i++) {
                entry->items[i] = entry->items[i + 1u];
            }
            entry->item_count--;
        }
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "removeObject:") == 0) {
        uint32_t i;
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        for (i = 0u; i < entry->item_count;) {
            if (entry->items[i] == a0) {
                memmove(&entry->items[i], &entry->items[i + 1u],
                        (size_t)(entry->item_count - i - 1u) * sizeof *entry->items);
                entry->item_count--;
            } else {
                i++;
            }
        }
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "removeAllObjects") == 0) {
        entry->item_count = 0u;
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "allObjects") == 0) {
        return ret_u32(call, make_array(f, entry->items, entry->item_count));
    }
    if (strcmp(sel, "componentsJoinedByString:") == 0) {
        char sep[64];
        char out[2048];
        size_t used = 0u;
        uint32_t i;
        call_arg_str(f, call, 0, sep, sizeof sep);
        out[0] = '\0';
        for (i = 0u; i < entry->item_count && used < sizeof out; i++) {
            char part[256];
            if (qs_foundation_read_string(f, entry->items[i], part,
                                          sizeof part) != QS_OK) {
                part[0] = '\0';
            }
            if (i > 0u) {
                used += (size_t)snprintf(out + used, sizeof out - used, "%s",
                                         sep);
            }
            used += (size_t)snprintf(out + used, sizeof out - used, "%s",
                                     part);
        }
        return ret_string_buf(call, f, out);
    }
    return QS_ERR_NOT_FOUND;
}

static int handle_dict(QsFoundation *f, QsObjcHostCall *call, int is_class) {
    const char *sel = call->selector;
    QsHostObject *entry;
    uint32_t a0, a1, i;
    if (is_class) {
        if (strcmp(sel, "dictionary") == 0 ||
            strcmp(sel, "dictionaryWithDictionary:") == 0 ||
            strcmp(sel, "dictionaryWithObjectsAndKeys:") == 0 ||
            strcmp(sel, "dictionaryWithObjects:forKeys:count:") == 0) {
            uint32_t obj = host_alloc_object(f, "NSDictionary");
            QsHostObject *ne = qs_foundation_ensure_host(f, obj, "NSDictionary");
            if (ne != NULL) {
                ne->kind = QS_HOST_DICT;
                if (strcmp(sel, "dictionaryWithDictionary:") == 0) {
                    const QsHostObject *src = qs_foundation_find_host(
                        f, qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0));
                    if (src != NULL && src->items != NULL &&
                        items_reserve(ne, src->item_count) == QS_OK) {
                        memcpy(ne->items, src->items,
                               (size_t)src->item_count * sizeof *src->items);
                        ne->item_count = src->item_count;
                    }
                } else if (strcmp(sel, "dictionaryWithObjects:forKeys:count:") == 0) {
                    uint32_t objs = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
                    uint32_t keys = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 1);
                    uint32_t count = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 2);
                    if (count > 0x4000u) { count = 0x4000u; }
                    if (objs != 0u && keys != 0u && count > 0u &&
                        items_reserve(ne, count * 2u) == QS_OK) {
                        for (i = 0u; i < count; i++) {
                            uint32_t k = 0u, v = 0u;
                            (void)qs_mem_read32(f->mem, keys + 4u * i, &k);
                            (void)qs_mem_read32(f->mem, objs + 4u * i, &v);
                            ne->items[ne->item_count++] = k;
                            ne->items[ne->item_count++] = v;
                        }
                    }
                }
            }
            return ret_u32(call, obj);
        }
        return QS_ERR_NOT_FOUND;
    }
    entry = qs_foundation_ensure_host(f, call->receiver, "NSDictionary");
    if (entry == NULL) {
        return QS_ERR_NOMEM;
    }
    entry->kind = QS_HOST_DICT;
    if (strcmp(sel, "init") == 0) {
        return ret_u32(call, call->receiver);
    }
    if (strcmp(sel, "count") == 0) {
        return ret_u32(call, entry->item_count / 2u);
    }
    if (strcmp(sel, "objectForKey:") == 0 ||
        strcmp(sel, "containsKey:") == 0) {
        int contains = strcmp(sel, "containsKey:") == 0;
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        for (i = 0u; i + 1u < entry->item_count; i += 2u) {
            int match = entry->items[i] == a0;
            if (!match && a0 != 0u) {
                char kb[128], qb[128];
                if (qs_foundation_read_string(f, entry->items[i], kb,
                                              sizeof kb) == QS_OK &&
                    qs_foundation_read_string(f, a0, qb, sizeof qb) == QS_OK &&
                    strcmp(kb, qb) == 0) {
                    match = 1;
                }
            }
            if (match) {
                return ret_u32(call, contains ? 1u : entry->items[i + 1u]);
            }
        }
        return ret_u32(call, 0u);
    }
    if (strcmp(sel, "setObject:forKey:") == 0 ||
        strcmp(sel, "setValue:forKey:") == 0) {
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        a1 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 1);
        for (i = 0u; i + 1u < entry->item_count; i += 2u) {
            if (entry->items[i] == a1) {
                entry->items[i + 1u] = a0;
                call->handled = 1;
                return QS_OK;
            }
        }
        if (items_reserve(entry, entry->item_count + 2u) == QS_OK) {
            entry->items[entry->item_count++] = a1;
            entry->items[entry->item_count++] = a0;
        }
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "removeObjectForKey:") == 0) {
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        for (i = 0u; i + 1u < entry->item_count; i += 2u) {
            if (entry->items[i] == a0) {
                uint32_t left = entry->item_count - i - 2u;
                if (left > 0u) {
                    memmove(&entry->items[i], &entry->items[i + 2u],
                            (size_t)left * sizeof *entry->items);
                }
                entry->item_count -= 2u;
                break;
            }
        }
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "removeAllObjects") == 0) {
        entry->item_count = 0u;
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "allKeys") == 0 || strcmp(sel, "allValues") == 0) {
        uint32_t out[256];
        uint32_t n = 0u;
        uint32_t offset = strcmp(sel, "allKeys") == 0 ? 0u : 1u;
        for (i = offset; i < entry->item_count && n < 256u; i += 2u) {
            out[n++] = entry->items[i];
        }
        return ret_u32(call, make_array(f, out, n));
    }
    return QS_ERR_NOT_FOUND;
}

static int handle_data(QsFoundation *f, QsObjcHostCall *call, int is_class) {
    const char *sel = call->selector;
    QsHostObject *entry;
    uint32_t a0, a1;
    if (is_class) {
        if (strcmp(sel, "data") == 0) {
            return ret_u32(call, make_data(f, NULL, 0u));
        }
        if (strcmp(sel, "dataWithBytes:length:") == 0 ||
            strcmp(sel, "dataWithBytesNoCopy:length:") == 0) {
            uint32_t addr = qs_objc_bridge_arg(call->bridge, call->cpu,
                                               call->kind, 0);
            uint32_t n = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind,
                                            1);
            uint8_t *tmp;
            uint32_t obj;
            if (n > QS_STR_MAX_BYTES) {
                return ret_u32(call, 0u);
            }
            tmp = n > 0u ? (uint8_t *)malloc(n) : NULL;
            if (n > 0u && tmp == NULL) {
                return ret_u32(call, 0u);
            }
            if (n > 0u && qs_mem_read(f->mem, addr, tmp, n) != QS_OK) {
                free(tmp);
                return ret_u32(call, 0u);
            }
            obj = make_data(f, tmp, n);
            free(tmp);
            return ret_u32(call, obj);
        }
        if (strcmp(sel, "dataWithContentsOfFile:") == 0) {
            char path[QS_VFS_PATH_MAX];
            uint8_t *data = NULL;
            uint32_t size = 0;
            if (call_arg_str(f, call, 0, path, sizeof path) != NULL &&
                qs_vfs_read(f->vfs, path, &data, &size) == QS_OK) {
                uint32_t obj = make_data(f, data, size);
                free(data);
                return ret_u32(call, obj);
            }
            return ret_u32(call, 0u);
        }
        return QS_ERR_NOT_FOUND;
    }
    entry = qs_foundation_ensure_host(f, call->receiver, "NSData");
    if (entry == NULL) {
        return QS_ERR_NOMEM;
    }
    entry->kind = QS_HOST_DATA;
    if (strcmp(sel, "init") == 0) {
        return ret_u32(call, call->receiver);
    }
    if (strcmp(sel, "initWithBytes:length:") == 0) {
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        a1 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 1);
        if (a1 <= QS_STR_MAX_BYTES) {
            uint8_t *tmp = a1 > 0u ? (uint8_t *)malloc(a1) : NULL;
            if (a1 == 0u || (tmp != NULL &&
                             qs_mem_read(f->mem, a0, tmp, a1) == QS_OK)) {
                (void)set_object_bytes(entry, tmp, a1);
            }
            free(tmp);
        }
        return ret_u32(call, call->receiver);
    }
    if (strcmp(sel, "initWithContentsOfFile:") == 0) {
        char path[QS_VFS_PATH_MAX];
        uint8_t *data = NULL;
        uint32_t size = 0;
        if (call_arg_str(f, call, 0, path, sizeof path) != NULL &&
            qs_vfs_read(f->vfs, path, &data, &size) == QS_OK) {
            (void)set_object_bytes(entry, data, size);
            free(data);
        }
        return ret_u32(call, call->receiver);
    }
    if (strcmp(sel, "writeToFile:atomically:") == 0 ||
        strcmp(sel, "writeToFile:options:error:") == 0) {
        char path[QS_VFS_PATH_MAX];
        int st;
        if (call_arg_str(f, call, 0, path, sizeof path) == NULL ||
            path[0] == '\0') {
            return ret_u32(call, 0u);
        }
        if (strcmp(sel, "writeToFile:options:error:") == 0) {
            uint32_t errp = qs_objc_bridge_arg(call->bridge, call->cpu,
                                               call->kind, 2u);
            if (errp != 0u) {
                put_u32(f, errp, 0u);
            }
        }
        st = qs_vfs_mem_write(f->vfs, path,
                              entry->bytes != NULL
                                  ? entry->bytes
                                  : (const uint8_t *)"",
                              entry->len);
        return ret_u32(call, st == QS_OK ? 1u : 0u);
    }
    if (strcmp(sel, "length") == 0) {
        return ret_u32(call, entry->len);
    }
    if (strcmp(sel, "bytes") == 0) {
        int err = 0;
        uint32_t buf;
        if (entry->len == 0u) {
            return ret_u32(call, 0u);
        }
        buf = qs_heap_alloc(f->heap, entry->len, 4u, &err);
        if (buf == 0u) {
            return ret_u32(call, 0u);
        }
        if (qs_mem_write(f->mem, buf, entry->bytes, entry->len) != QS_OK) {
            return ret_u32(call, 0u);
        }
        return ret_u32(call, buf);
    }
    if (strcmp(sel, "getBytes:length:") == 0 ||
        strcmp(sel, "getBytes:range:") == 0) {
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        a1 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 1);
        if (a1 > entry->len) {
            a1 = entry->len;
        }
        if (a0 != 0u && a1 > 0u) {
            (void)qs_mem_write(f->mem, a0, entry->bytes, a1);
        }
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "subdataWithRange:") == 0) {
        uint32_t start = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind,
                                            0);
        uint32_t n = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind,
                                        1);
        if (start > entry->len) {
            start = entry->len;
        }
        if (n > entry->len - start) {
            n = entry->len - start;
        }
        return ret_u32(call, make_data(f, entry->bytes + start, n));
    }
    if (strcmp(sel, "copy") == 0) {
        return ret_u32(call, make_data(f, entry->bytes, entry->len));
    }
    return QS_ERR_NOT_FOUND;
}

static int handle_url(QsFoundation *f, QsObjcHostCall *call, int is_class) {
    const char *sel = call->selector;
    QsHostObject *entry;
    const char *path;
    if (is_class) {
        if (strcmp(sel, "fileURLWithPath:") == 0 ||
            strcmp(sel, "URLWithString:") == 0) {
            char tmp[QS_VFS_PATH_MAX];
            uint32_t obj = host_alloc_object(f, "NSURL");
            QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSURL");
            call_arg_str(f, call, 0, tmp, sizeof tmp);
            if (e != NULL) {
                e->kind = QS_HOST_URL;
                (void)set_object_bytes(e, (const uint8_t *)tmp,
                                       (uint32_t)strlen(tmp));
            }
            return ret_u32(call, obj);
        }
        if (strcmp(sel, "URLWithString:relativeToURL:") == 0) {
            char tmp[QS_VFS_PATH_MAX];
            uint32_t obj = host_alloc_object(f, "NSURL");
            QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSURL");
            call_arg_str(f, call, 0, tmp, sizeof tmp);
            if (e != NULL) {
                e->kind = QS_HOST_URL;
                (void)set_object_bytes(e, (const uint8_t *)tmp,
                                       (uint32_t)strlen(tmp));
            }
            return ret_u32(call, obj);
        }
        return QS_ERR_NOT_FOUND;
    }
    entry = qs_foundation_ensure_host(f, call->receiver, "NSURL");
    if (entry == NULL) {
        return QS_ERR_NOMEM;
    }
    entry->kind = QS_HOST_URL;
    if (entry->bytes == NULL) {
        (void)set_object_bytes(entry, (const uint8_t *)"", 0u);
    }
    path = (const char *)entry->bytes;
    if (strcmp(sel, "path") == 0 || strcmp(sel, "relativePath") == 0 ||
        strcmp(sel, "absoluteString") == 0 ||
        strcmp(sel, "fileSystemRepresentation") == 0) {
        return ret_string_buf(call, f, path);
    }
    if (strcmp(sel, "lastPathComponent") == 0) {
        return ret_string_buf(call, f, path_last_component(path));
    }
    if (strcmp(sel, "pathExtension") == 0) {
        char ext[64];
        path_extension(path, ext, sizeof ext);
        return ret_string_buf(call, f, ext);
    }
    if (strcmp(sel, "URLByAppendingPathComponent:") == 0) {
        char comp[256];
        call_arg_str(f, call, 0, comp, sizeof comp);
        return ret_u32(call, join_path(f, path, comp, 0));
    }
    if (strcmp(sel, "URLByAppendingPathExtension:") == 0) {
        char comp[64];
        call_arg_str(f, call, 0, comp, sizeof comp);
        return ret_u32(call, join_path(f, path, comp, 1));
    }
    return QS_ERR_NOT_FOUND;
}

static int handle_bundle(QsFoundation *f, QsObjcHostCall *call, int is_class) {
    const char *sel = call->selector;
    QsHostObject *entry;
    if (is_class) {
        if (strcmp(sel, "mainBundle") == 0) {
            uint32_t obj = shared_object(f, &f->main_bundle, "NSBundle");
            QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSBundle");
            if (e != NULL) {
                e->kind = QS_HOST_BUNDLE;
                (void)set_object_bytes(
                    e, (const uint8_t *)QS_VFS_BUNDLE_PREFIX,
                    (uint32_t)strlen(QS_VFS_BUNDLE_PREFIX));
            }
            return ret_u32(call, obj);
        }
        return QS_ERR_NOT_FOUND;
    }
    entry = qs_foundation_ensure_host(f, call->receiver, "NSBundle");
    if (entry == NULL) {
        return QS_ERR_NOMEM;
    }
    entry->kind = QS_HOST_BUNDLE;
    if (strcmp(sel, "bundlePath") == 0 ||
        strcmp(sel, "resourcePath") == 0 ||
        strcmp(sel, "builtInPlugInsPath") == 0) {
        return ret_string_buf(call, f, QS_VFS_BUNDLE_PREFIX);
    }
    if (strcmp(sel, "executablePath") == 0) {
        return ret_u32(call, bundle_string(f, "/gangstar4"));
    }
    if (strcmp(sel, "bundleIdentifier") == 0) {
        return ret_string_buf(call, f, "com.gameloft.gangstar4");
    }
    if (strcmp(sel, "pathForResource:ofType:") == 0) {
        char name[256], type[64], suffix[384];
        call_arg_str(f, call, 0, name, sizeof name);
        call_arg_str(f, call, 1, type, sizeof type);
        if (type[0] != '\0') {
            snprintf(suffix, sizeof suffix, "/%s.%s", name, type);
        } else {
            snprintf(suffix, sizeof suffix, "/%s", name);
        }
        return ret_u32(call, bundle_string(f, suffix));
    }
    if (strcmp(sel, "pathForResource:ofType:inDirectory:") == 0) {
        char name[256], type[64], dir[256], suffix[700];
        call_arg_str(f, call, 0, name, sizeof name);
        call_arg_str(f, call, 1, type, sizeof type);
        call_arg_str(f, call, 2, dir, sizeof dir);
        snprintf(suffix, sizeof suffix, "/%s/%s%s%s", dir, name,
                 type[0] != '\0' ? "." : "", type);
        return ret_u32(call, bundle_string(f, suffix));
    }
    if (strcmp(sel, "infoDictionary") == 0) {
        uint32_t items[8];
        uint32_t n = 0u;
        items[n++] = make_string(f, "CFBundleIdentifier");
        items[n++] = make_string(f, "com.gameloft.gangstar4");
        items[n++] = make_string(f, "CFBundleShortVersionString");
        items[n++] = make_string(f, "1.6.1");
        items[n++] = make_string(f, "CFBundleVersion");
        items[n++] = make_string(f, "1.6.1");
        items[n++] = make_string(f, "CFBundleExecutable");
        items[n++] = make_string(f, "gangstar4");
        {
            uint32_t obj = host_alloc_object(f, "NSDictionary");
            QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSDictionary");
            if (e != NULL) {
                e->kind = QS_HOST_DICT;
                (void)items_reserve(e, n);
                memcpy(e->items, items, (size_t)n * sizeof *items);
                e->item_count = n;
            }
            return ret_u32(call, obj);
        }
    }
    if (strcmp(sel, "objectForInfoDictionaryKey:") == 0 ||
        strcmp(sel, "localizedInfoDictionary") == 0) {
        char key[128];
        call_arg_str(f, call, 0, key, sizeof key);
        if (strcmp(key, "CFBundleIdentifier") == 0) {
            return ret_string_buf(call, f, "com.gameloft.gangstar4");
        }
        if (strcmp(key, "CFBundleVersion") == 0 ||
            strcmp(key, "CFBundleShortVersionString") == 0) {
            return ret_string_buf(call, f, "1.6.1");
        }
        if (strcmp(key, "CFBundleExecutable") == 0 ||
            strcmp(key, "CFBundleName") == 0) {
            return ret_string_buf(call, f, "gangstar4");
        }
        if (strcmp(key, "MinimumOSVersion") == 0) {
            return ret_string_buf(call, f, "6.0");
        }
        if (strcmp(key, "CFBundleResourcePath") == 0) {
            return ret_string_buf(call, f, QS_VFS_BUNDLE_PREFIX);
        }
        return ret_u32(call, 0u);
    }
    if (strcmp(sel, "localizedStringForKey:value:table:") == 0) {
        char key[256], value[256];
        call_arg_str(f, call, 0, key, sizeof key);
        call_arg_str(f, call, 1, value, sizeof value);
        return ret_string_buf(call, f, key);
    }
    return QS_ERR_NOT_FOUND;
}

static QsHostObject *timer_from_receiver(QsFoundation *f, uint32_t obj) {
    QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSTimer");
    if (e != NULL && e->kind == QS_HOST_TIMER) {
        return e;
    }
    return e;
}

int qs_foundation_add_runloop_source(QsFoundation *f, int kind,
                                     uint32_t object, const char *mode) {
    uint32_t i, slot = QS_FOUNDATION_MAX_SOURCES;
    if (f == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < QS_FOUNDATION_MAX_SOURCES; i++) {
        QsRunLoopSource *src = &f->sources[i];
        if (src->used && src->object == object) {
            src->kind = kind;
            if (mode != NULL) {
                snprintf(src->mode, sizeof src->mode, "%s", mode);
            }
            f->runloop_sources_changed++;
            return QS_OK;
        }
        if (!src->used && slot == QS_FOUNDATION_MAX_SOURCES) {
            slot = i;
        }
    }
    if (slot == QS_FOUNDATION_MAX_SOURCES) {
        return QS_ERR_RANGE;
    }
    memset(&f->sources[slot], 0, sizeof f->sources[slot]);
    f->sources[slot].used = 1;
    f->sources[slot].kind = kind;
    f->sources[slot].object = object;
    if (mode != NULL) {
        snprintf(f->sources[slot].mode, sizeof f->sources[slot].mode, "%s",
                 mode);
    }
    f->runloop_sources_changed++;
    return QS_OK;
}

int qs_foundation_remove_runloop_source(QsFoundation *f, uint32_t object) {
    uint32_t i;
    if (f == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < QS_FOUNDATION_MAX_SOURCES; i++) {
        if (f->sources[i].used && f->sources[i].object == object) {
            f->sources[i].used = 0;
            f->runloop_sources_changed++;
            return QS_OK;
        }
    }
    return QS_ERR_NOT_FOUND;
}

uint32_t qs_foundation_pending_runloop_sources(const QsFoundation *f) {
    uint32_t i, n = 0u;
    if (f == NULL) {
        return 0u;
    }
    for (i = 0u; i < QS_FOUNDATION_MAX_SOURCES; i++) {
        if (f->sources[i].used) {
            n++;
        }
    }
    return n;
}

static int runloop_fire_source(QsFoundation *f, const char *mode) {
    uint32_t i;
    for (i = 0u; i < QS_FOUNDATION_MAX_SOURCES; i++) {
        QsRunLoopSource *src = &f->sources[i];
        if (!src->used) {
            continue;
        }
        if (mode != NULL && mode[0] != '\0' && src->mode[0] != '\0' &&
            strcmp(src->mode, mode) != 0) {
            continue;
        }
        src->fires++;
        f->runloop_source_fires++;
        return 1;
    }
    return 0;
}

static int handle_runloop(QsFoundation *f, QsObjcHostCall *call, int is_class) {
    const char *sel = call->selector;
    if (is_class) {
        if (strcmp(sel, "currentRunLoop") == 0 ||
            strcmp(sel, "mainRunLoop") == 0) {
            uint32_t obj = shared_object(f, &f->runloop, "NSRunLoop");
            return ret_u32(call, obj);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(sel, "currentMode") == 0 ||
        strcmp(sel, "currentCommonModes") == 0) {
        return ret_string_buf(call, f, "NSDefaultRunLoopMode");
    }
    if (strcmp(sel, "addTimer:forMode:") == 0) {
        uint32_t timer = qs_objc_bridge_arg(call->bridge, call->cpu,
                                            call->kind, 0);
        QsHostObject *e = timer_from_receiver(f, timer);
        if (e != NULL) {
            e->flag = 1;
            e->timer_scheduled = 1;
            if (e->timer_due_ms == 0u) {
                e->timer_due_ms = f->now_ms + e->timer_interval_ms;
            }
        }
        f->runloop_timers_added++;
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "removeTimer:") == 0) {
        uint32_t timer = qs_objc_bridge_arg(call->bridge, call->cpu,
                                            call->kind, 0);
        QsHostObject *e = timer_from_receiver(f, timer);
        if (e != NULL) {
            e->flag = 0;
        }
        f->runloop_timers_removed++;
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "containsTimer:") == 0) {
        uint32_t timer = qs_objc_bridge_arg(call->bridge, call->cpu,
                                            call->kind, 0);
        const QsHostObject *e = qs_foundation_find_host(f, timer);
        return ret_u32(call, e != NULL && e->flag ? 1u : 0u);
    }
    if (strcmp(sel, "run") == 0) {
        f->runloop_runs++;
        f->runloop_stopped = 0;
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "runMode:beforeDate:") == 0) {
        uint32_t fired = 0u;
        int st;
        f->runloop_runs++;
        f->runloop_stopped = 0;
        if (f->now_ms == 0u) {
            f->now_ms = 16u;
        } else {
            f->now_ms += 16u;
        }
        st = qs_foundation_pump_timers(f, call->cpu, f->now_ms, 1u, &fired);
        if (st == QS_REDIRECT) {
            call->handled = 1;
            return QS_REDIRECT;
        }
        if (fired == 0u && !f->runloop_stopped) {
            char mode[64];
            uint32_t a0 = qs_objc_bridge_arg(call->bridge, call->cpu,
                                             call->kind, 0);
            char tmp[64];
            mode[0] = '\0';
            if (qs_foundation_read_string(f, a0, tmp, sizeof tmp) == QS_OK) {
                snprintf(mode, sizeof mode, "%s", tmp);
            }
            fired = (uint32_t)runloop_fire_source(f, mode[0] != '\0' ? mode
                                                                       : NULL);
        }
        return ret_u32(call, fired != 0u ? 1u : 0u);
    }
    if (strcmp(sel, "runUntilDate:") == 0) {
        uint32_t fired = 0u;
        int st = QS_OK;
        f->runloop_runs++;
        f->runloop_stopped = 0;
        if (f->now_ms == 0u) {
            f->now_ms = 16u;
        } else {
            f->now_ms += 16u;
        }
        st = qs_foundation_pump_timers(f, call->cpu, f->now_ms, 2u, &fired);
        if (st == QS_REDIRECT) {
            call->handled = 1;
            return QS_REDIRECT;
        }
        if (fired == 0u && !f->runloop_stopped) {
            (void)runloop_fire_source(f, NULL);
        }
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "limitDateForMode:") == 0) {
        return ret_u32(call, 0u);
    }
    if (strcmp(sel, "addPort:forMode:") == 0) {
        uint32_t port = qs_objc_bridge_arg(call->bridge, call->cpu,
                                           call->kind, 0);
        uint32_t mode_arg = qs_objc_bridge_arg(call->bridge, call->cpu,
                                               call->kind, 1);
        char mode[64];
        int st;
        mode[0] = '\0';
        (void)qs_foundation_read_string(f, mode_arg, mode, sizeof mode);
        st = qs_foundation_add_runloop_source(f, 1, port, mode);
        call->handled = 1;
        return st == QS_OK ? QS_OK : QS_ERR_RANGE;
    }
    if (strcmp(sel, "removePort:forMode:") == 0) {
        uint32_t port = qs_objc_bridge_arg(call->bridge, call->cpu,
                                           call->kind, 0);
        (void)qs_foundation_remove_runloop_source(f, port);
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "addObserver:forKeyPath:options:context:") == 0) {
        uint32_t obs = qs_objc_bridge_arg(call->bridge, call->cpu,
                                          call->kind, 0);
        (void)qs_foundation_add_runloop_source(f, 2, obs, NULL);
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(sel, "removeObserver:forKeyPath:") == 0) {
        uint32_t obs = qs_objc_bridge_arg(call->bridge, call->cpu,
                                          call->kind, 0);
        (void)qs_foundation_remove_runloop_source(f, obs);
        call->handled = 1;
        return QS_OK;
    }
    return QS_ERR_NOT_FOUND;
}

static int handle_filemanager(QsFoundation *f, QsObjcHostCall *call,
                              int is_class) {
    const char *sel = call->selector;
    char path[QS_VFS_PATH_MAX];
    uint32_t a0, a1;
    if (is_class) {
        if (strcmp(sel, "defaultManager") == 0) {
            uint32_t obj = shared_object(f, &f->file_manager, "NSFileManager");
            return ret_u32(call, obj);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(sel, "fileExistsAtPath:") == 0 ||
        strcmp(sel, "fileExistsAtPath:isDirectory:") == 0) {
        int is_dir = 0, exists;
        uint32_t size = 0;
        call_arg_str(f, call, 0, path, sizeof path);
        a1 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 1);
        exists = qs_vfs_stat(f->vfs, path, &size, &is_dir) == QS_OK;
        if (a1 != 0u) {
            put_u32(f, a1, exists && is_dir ? 1u : 0u);
        }
        return ret_u32(call, exists ? 1u : 0u);
    }
    if (strcmp(sel, "contentsOfDirectoryAtPath:error:") == 0) {
        uint32_t errp;
        uint32_t obj;
        ArrayCollect ac;
        call_arg_str(f, call, 0, path, sizeof path);
        errp = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 1);
        if (errp != 0u) {
            put_u32(f, errp, 0u);
        }
        memset(&ac, 0, sizeof ac);
        ac.f = f;
        if (qs_vfs_listdir(f->vfs, path, array_collect_cb, &ac) != QS_OK) {
            free(ac.items);
            return ret_u32(call, 0u);
        }
        obj = make_array(f, ac.items, ac.count);
        free(ac.items);
        return ret_u32(call, obj);
    }
    if (strcmp(sel, "createDirectoryAtPath:withIntermediateDirectories:attributes:error:") ==
            0 ||
        strcmp(sel, "createDirectoryAtPath:attributes:") == 0) {
        uint32_t errp = qs_objc_bridge_arg(
            call->bridge, call->cpu, call->kind,
            strcmp(sel, "createDirectoryAtPath:attributes:") == 0 ? 1 : 3);
        call_arg_str(f, call, 0, path, sizeof path);
        if (errp != 0u) {
            put_u32(f, errp, 0u);
        }
        return ret_u32(call,
                       qs_vfs_mem_mkdir(f->vfs, path) == QS_OK ? 1u : 0u);
    }
    if (strcmp(sel, "removeItemAtPath:error:") == 0) {
        call_arg_str(f, call, 0, path, sizeof path);
        a1 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 1);
        if (a1 != 0u) {
            put_u32(f, a1, 0u);
        }
        return ret_u32(call,
                       qs_vfs_mem_remove(f->vfs, path) == QS_OK ? 1u : 0u);
    }
    if (strcmp(sel, "createFileAtPath:contents:attributes:") == 0) {
        a0 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 0);
        (void)a0;
        call_arg_str(f, call, 0, path, sizeof path);
        a1 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 1);
        if (a1 == 0u) {
            static const uint8_t empty[1] = {0};
            return ret_u32(call,
                           qs_vfs_mem_write(f->vfs, path, empty, 0u) == QS_OK
                               ? 1u
                               : 0u);
        }
        {
            const QsHostObject *e = qs_foundation_find_host(f, a1);
            const uint8_t *bytes = e != NULL ? e->bytes : NULL;
            uint32_t len = e != NULL ? e->len : 0u;
            if (bytes == NULL && len > 0u) {
                return ret_u32(call, 0u);
            }
            return ret_u32(call,
                           qs_vfs_mem_write(f->vfs, path,
                                            bytes != NULL ? bytes
                                                          : (const uint8_t *)"",
                                            len) == QS_OK
                               ? 1u
                               : 0u);
        }
    }
    if (strcmp(sel, "setAttributes:ofItemAtPath:error:") == 0 ||
        strcmp(sel, "useProtectedFileSystem") == 0) {
        return ret_u32(call, 1u);
    }
    if (strcmp(sel, "URLsForDirectory:inDomains:") == 0) {
        return ret_u32(call, make_array(f, NULL, 0u));
    }
    if (strcmp(sel, "destinationOfSymbolicLinkAtPath:error:") == 0 ||
        strcmp(sel, "attributesOfItemAtPath:error:") == 0) {
        return ret_u32(call, 0u);
    }
    if (strcmp(sel, "attributesOfFileSystemForPath:error:") == 0) {
        uint32_t obj;
        QsHostObject *ne;
        static const struct {
            const char *key;
            uint64_t value;
        } attrs[] = {
            {"NSFileSystemFreeSize", 0x200000000ull},
            {"NSFileSystemSize", 0x400000000ull},
            {"NSFileSystemFreeNodes", 100000ull},
            {"NSFileSystemNodes", 200000ull},
        };
        uint32_t k, v;
        uint32_t i;
        call_arg_str(f, call, 0, path, sizeof path);
        a1 = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind, 1);
        if (a1 != 0u) {
            put_u32(f, a1, 0u);
        }
        obj = host_alloc_object(f, "NSDictionary");
        ne = qs_foundation_ensure_host(f, obj, "NSDictionary");
        if (ne == NULL) {
            return QS_ERR_NOMEM;
        }
        ne->kind = QS_HOST_DICT;
        for (i = 0u; i < (uint32_t)(sizeof attrs / sizeof attrs[0]); i++) {
            k = make_string(f, attrs[i].key);
            v = make_number(f, attrs[i].value);
            /* make_string/make_number can grow f->objects and move it. */
            ne = qs_foundation_ensure_host(f, obj, "NSDictionary");
            if (ne == NULL) {
                return QS_ERR_NOMEM;
            }
            if (items_reserve(ne, ne->item_count + 2u) != QS_OK) {
                return QS_ERR_NOMEM;
            }
            ne->items[ne->item_count++] = k;
            ne->items[ne->item_count++] = v;
        }
        return ret_u32(call, obj);
    }
    return QS_ERR_NOT_FOUND;
}

static int handle_uuid(QsFoundation *f, QsObjcHostCall *call, int is_class) {
    const char *sel = call->selector;
    QsHostObject *entry;
    if (is_class) {
        if (strcmp(sel, "UUID") == 0) {
            uint32_t obj = host_alloc_object(f, "NSUUID");
            QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSUUID");
            if (e != NULL) {
                e->kind = QS_HOST_UUID;
                (void)set_object_bytes(e,
                                       (const uint8_t *)"00000000-0000-0000-0000-000000000000",
                                       36u);
            }
            return ret_u32(call, obj);
        }
        return QS_ERR_NOT_FOUND;
    }
    entry = qs_foundation_ensure_host(f, call->receiver, "NSUUID");
    if (entry == NULL) {
        return QS_ERR_NOMEM;
    }
    entry->kind = QS_HOST_UUID;
    if (strcmp(sel, "init") == 0) {
        (void)set_object_bytes(entry,
                               (const uint8_t *)"00000000-0000-0000-0000-000000000000",
                               36u);
        return ret_u32(call, call->receiver);
    }
    if (strcmp(sel, "UUIDString") == 0) {
        if (entry->len == 36u && entry->bytes != NULL) {
            return ret_u32(call, make_shadow_string(f, entry->bytes, 36u));
        }
        return ret_string_buf(call, f, "00000000-0000-0000-0000-000000000000");
    }
    if (strcmp(sel, "isEqual:") == 0) {
        uint32_t other = qs_objc_bridge_arg(call->bridge, call->cpu, call->kind,
                                            0);
        const uint8_t *data = NULL;
        uint32_t len = 0u;
        if (extract_bytes(f, other, &data, &len) != QS_OK) {
            return ret_u32(call, 0u);
        }
        return ret_u32(call, len == entry->len &&
                                 (len == 0u ||
                                  (entry->bytes != NULL &&
                                   memcmp(data, entry->bytes, len) == 0)));
    }
    return QS_ERR_NOT_FOUND;
}

static int class_index_for_object(QsFoundation *f, uint32_t obj);

static uint32_t guest_alloc_cstr(QsFoundation *f, const char *text);

static void queue_pending(QsFoundation *f, uint32_t target,
                          const char *selector, uint32_t arg0,
                          uint32_t arg1) {
    QsPendingCallback *p;
    if (f == NULL || target == 0u || selector == NULL ||
        f->pending_count >= QS_FOUNDATION_MAX_PENDING) {
        return;
    }
    p = &f->pending[f->pending_count];
    p->target = target;
    p->selector = guest_alloc_cstr(f, selector);
    p->arg0 = arg0;
    p->arg1 = arg1;
    p->is_block = 0;
    if (p->selector != 0u) {
        f->pending_count++;
    }
}

static void queue_pending_block(QsFoundation *f, uint32_t block,
                                uint32_t invoke, uint32_t arg0,
                                uint32_t arg1) {
    QsPendingCallback *p;
    if (f == NULL || block == 0u || invoke == 0u ||
        f->pending_count >= QS_FOUNDATION_MAX_PENDING) {
        return;
    }
    p = &f->pending[f->pending_count];
    p->target = block;
    p->selector = invoke;
    p->arg0 = arg0;
    p->arg1 = arg1;
    p->is_block = 1;
    f->pending_count++;
}

static uint32_t make_offline_error(QsFoundation *f) {
    uint32_t obj = host_alloc_object(f, "NSError");
    QsHostObject *e;
    if (obj == 0u) {
        return 0u;
    }
    e = qs_foundation_ensure_host(f, obj, "NSError");
    if (e != NULL) {
        (void)set_object_bytes(
            e,
            (const uint8_t *)"The Internet connection appears to be offline.",
            (uint32_t)strlen(
                "The Internet connection appears to be offline."));
    }
    return obj;
}

static int handle_ui_callbacks(QsFoundation *f, QsObjcHostCall *call,
                               int is_class) {
    const char *sel = call->selector;
    const char *cls =
        call->cls != NULL ? call->cls->name : "";
    {
        const char *tcls = getenv("QS_TRACE_CLS");
        if (tcls != NULL && tcls[0] != '\0' &&
            (strcmp(tcls, cls) == 0 ||
             (strcmp(tcls, "GK") == 0 && strncmp(cls, "GK", 2) == 0))) {
            fprintf(stderr,
                    "QS_CLS_CALL %s%s %s recv=0x%08x a0=0x%08x a1=0x%08x "
                    "a2=0x%08x a3=0x%08x lr=0x%08x\n",
                    is_class ? "+" : "-", cls, sel,
                    (unsigned)call->receiver,
                    (unsigned)qs_objc_bridge_arg(call->bridge, call->cpu,
                                                 call->kind, 0),
                    (unsigned)qs_objc_bridge_arg(call->bridge, call->cpu,
                                                 call->kind, 1),
                    (unsigned)qs_objc_bridge_arg(call->bridge, call->cpu,
                                                 call->kind, 2),
                    (unsigned)qs_objc_bridge_arg(call->bridge, call->cpu,
                                                 call->kind, 3),
                    (unsigned)call->cpu->r[14]);
            fflush(stderr);
        }
    }
    if (strcmp(cls, "UIWebView") == 0 &&
        (strcmp(sel, "stopLoading") == 0 ||
         strcmp(sel, "loadRequest:") == 0)) {
        call->handled = 1;
        call->cpu->r[0] = call->receiver;
        return QS_OK;
    }
    if (strcmp(sel, "performSelectorInBackground:withObject:") == 0) {
        uint32_t target_sel = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                 call->kind, 0);
        uint32_t target_obj = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                 call->kind, 1);
        char target[QS_OBJC_MAX_SELECTOR];
        int idx;
        uint32_t imp = 0u;
        target[0] = 0;
        if (qs_foundation_read_string(f, target_sel, target,
                                      sizeof target) == QS_OK &&
            target[0] != 0) {
            idx = class_index_for_object(f, call->receiver);
            if (idx >= 0) {
                imp = qs_objc_lookup_method_from_index(f->reg, idx, target, 0);
            }
        }
        if (getenv("QS_TRACE_SELECTORS") != NULL) {
            fprintf(stderr,
                    "QS_PERFORM_SEL_BG recv=0x%08x cls=%s target=[%s] "
                    "obj=0x%08x imp=0x%08x\n",
                    (unsigned)call->receiver, cls, target,
                    (unsigned)target_obj, (unsigned)imp);
            fflush(stderr);
        }
        call->handled = 1;
        if (imp != 0u) {
            uint32_t tid = 0u;
            int tst = qs_threads_create_dispatch(f->mem, imp & ~1u,
                                                 call->receiver, target_sel,
                                                 target_obj, &tid);
            if (tst != QS_OK) {
                fprintf(stderr, "QS_PERFORM_SEL_BG spawn failed st=%d\n", tst);
                fflush(stderr);
            }
        }
        call->cpu->r[0] = call->receiver;
        return QS_OK;
    }
    if (strcmp(sel, "performSelectorOnMainThread:withObject:waitUntilDone:") == 0) {
        uint32_t target_sel = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                 call->kind, 0);
        uint32_t target_obj = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                 call->kind, 1);
        char target[QS_OBJC_MAX_SELECTOR];
        int idx;
        uint32_t imp = 0u;
        target[0] = 0;
        if (qs_foundation_read_string(f, target_sel, target,
                                      sizeof target) == QS_OK &&
            target[0] != 0) {
            idx = class_index_for_object(f, call->receiver);
            if (idx >= 0) {
                imp = qs_objc_lookup_method_from_index(f->reg, idx, target, 0);
            }
        }
        if (getenv("QS_TRACE_SELECTORS") != NULL) {
            fprintf(stderr,
                    "QS_PERFORM_SEL recv=0x%08x cls=%s target=[%s] "
                    "obj=0x%08x imp=0x%08x\n",
                    (unsigned)call->receiver, cls, target,
                    (unsigned)target_obj, (unsigned)imp);
            fflush(stderr);
        }
        call->handled = 1;
        if (imp != 0u) {
            call->cpu->r[0] = call->receiver;
            call->cpu->r[1] = target_sel;
            call->cpu->r[2] = target_obj;
            call->cpu->r[3] = 0u;
            call->cpu->r[15] = imp & ~1u;
            return QS_REDIRECT;
        }
        return QS_OK;
    }
    if (strcmp(cls, "NSDateFormatter") == 0) {
        if (strcmp(sel, "setDateFormat:") == 0) {
            QsHostObject *entry = qs_foundation_ensure_host(f, call->receiver, "NSDateFormatter");
            char fmt[128];
            call_arg_str(f, call, 0, fmt, sizeof fmt);
            if (entry != NULL) {
                (void)set_object_bytes(entry, (const uint8_t *)fmt, (uint32_t)strlen(fmt));
            }
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "stringFromDate:") == 0) {
            return ret_string_buf(call, f, "1970-01-01 00:00:00");
        }
    }
    if (is_class && strcmp(sel, "sharedManager") == 0) {
        if (strcmp(cls, "ASIdentifierManager") == 0) {
            return ret_u32(call, shared_object(f, &f->as_identifier_manager,
                                               "ASIdentifierManager"));
        }
        call->handled = 1;
        call->cpu->r[0] = 0u;
        return QS_OK;
    }
    if ((strcmp(cls, "NSMutableURLRequest") == 0 ||
         strcmp(cls, "NSURLRequest") == 0)) {
        if (is_class && (strcmp(sel, "requestWithURL:") == 0 ||
                         strcmp(sel, "requestWithURL:cachePolicy:timeoutInterval:") == 0)) {
            return ret_u32(call, host_alloc_object(f, cls));
        }
        if (!is_class && (strcmp(sel, "setHTTPBody:") == 0 ||
                          strcmp(sel, "setHTTPBodyStream:") == 0 ||
                          strcmp(sel, "setHTTPMethod:") == 0 ||
                          strcmp(sel, "setValue:forHTTPHeaderField:") == 0 ||
                          strcmp(sel, "addValue:forHTTPHeaderField:") == 0 ||
                          strcmp(sel, "setAllHTTPHeaderFields:") == 0 ||
                          strcmp(sel, "setCachePolicy:") == 0 ||
                          strcmp(sel, "setTimeoutInterval:") == 0 ||
                          strcmp(sel, "setHTTPShouldHandleCookies:") == 0)) {
            call->handled = 1;
            return QS_OK;
        }
    }
    if (strcmp(cls, "NSURLConnection") == 0 && !is_class) {
        if (strcmp(sel, "initWithRequest:delegate:startImmediately:") == 0 ||
            strcmp(sel, "initWithRequest:delegate:") == 0) {
            uint32_t delegate = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                   call->kind, 1);
            QsHostObject *e = qs_foundation_ensure_host(
                f, call->receiver, "NSURLConnection");
            if (e != NULL) {
                e->target = delegate;
                e->delegate = delegate;
                e->flag = 1;
                if (getenv("QS_TRACE_NET") != NULL) {
                    fprintf(stderr,
                            "QS_NET connect=0x%08x delegate=0x%08x sel=%s\n",
                            (unsigned)call->receiver, (unsigned)delegate, sel);
                    fflush(stderr);
                }
                queue_pending(f, delegate, "connection:didFailWithError:",
                              call->receiver, make_offline_error(f));
            }
            return ret_u32(call, call->receiver);
        }
        if (strcmp(sel, "start") == 0 || strcmp(sel, "cancel") == 0) {
            call->handled = 1;
            return QS_OK;
        }
    }
    if (strcmp(cls, "GKTurnBasedMatch") == 0 ||
        strcmp(cls, "GKAchievement") == 0 ||
        strcmp(cls, "GKPlayer") == 0) {
        if (is_class &&
            (strcmp(sel, "loadMatchesWithCompletionHandler:") == 0 ||
             strcmp(sel, "loadAchievementsWithCompletionHandler:") == 0 ||
             strcmp(sel, "loadPlayersForIdentifiers:withCompletionHandler:") == 0)) {
            int block_arg =
                strcmp(sel, "loadPlayersForIdentifiers:withCompletionHandler:") == 0
                    ? 1 : 0;
            uint32_t handler = qs_objc_bridge_arg(call->bridge,
                                                   call->cpu, call->kind,
                                                   block_arg);
            if (handler != 0u) {
                uint32_t copy = qs_objc_bridge_block_copy(call->bridge,
                                                           handler);
                uint32_t invoke = 0u;
                if (copy != 0u &&
                    qs_mem_read32(f->mem, copy + 12u, &invoke) == QS_OK &&
                    invoke != 0u) {
                    if (copy != handler &&
                        f->block_copy_count < QS_FOUNDATION_MAX_BLOCK_COPIES) {
                        f->block_copies[f->block_copy_count++] = copy;
                    }
                    {
                        uint32_t players = make_array(f, NULL, 0u);
                        if (strcmp(sel, "loadPlayersForIdentifiers:withCompletionHandler:") == 0) {
                            uint32_t player = host_alloc_object(f, "GKPlayer");
                            if (player != 0u) {
                                players = make_array(f, &player, 1u);
                            }
                        }
                        queue_pending_block(f, copy, invoke, players, 0u);
                    }
                }
            }
            call->handled = 1;
            return QS_OK;
        }
    }
    if (strcmp(cls, "GKLocalPlayer") == 0) {
        if (is_class && strcmp(sel, "localPlayer") == 0) {
            return ret_u32(call, shared_object(f, &f->gk_local_player,
                                               "GKLocalPlayer"));
        }
        if (!is_class) {
            if (strcmp(sel, "playerID") == 0) {
                return ret_string_buf(call, f, "QuarkstarLocalPlayer");
            }
            if (strcmp(sel, "alias") == 0 || strcmp(sel, "displayName") == 0) {
                return ret_string_buf(call, f, "Player");
            }
            if (strcmp(sel, "isAuthenticated") == 0) {
                return ret_u32(call, 1u);
            }
            if (strcmp(sel, "isUnderage") == 0 ||
                strcmp(sel, "authenticateHandler") == 0) {
                return ret_u32(call, 0u);
            }
            if (strcmp(sel, "setAuthenticateHandler:") == 0) {
                uint32_t handler = qs_objc_bridge_arg(call->bridge,
                                                       call->cpu,
                                                       call->kind, 0);
                if (handler != 0u) {
                    uint32_t copy = qs_objc_bridge_block_copy(call->bridge,
                                                               handler);
                    uint32_t invoke = 0u;
                    if (copy != 0u &&
                        qs_mem_read32(f->mem, copy + 12u, &invoke) == QS_OK &&
                        invoke != 0u) {
                        if (copy != handler &&
                            f->block_copy_count <
                                QS_FOUNDATION_MAX_BLOCK_COPIES) {
                            f->block_copies[f->block_copy_count++] = copy;
                        }
                        queue_pending_block(f, copy, invoke, 0u, 0u);
                    }
                }
                call->handled = 1;
                return QS_OK;
            }
        }
    }
    if (strcmp(cls, "GKPlayer") == 0 && !is_class) {
        if (strcmp(sel, "playerID") == 0) {
            return ret_string_buf(call, f, "QuarkstarLocalPlayer");
        }
        if (strcmp(sel, "alias") == 0 || strcmp(sel, "displayName") == 0) {
            return ret_string_buf(call, f, "Player");
        }
        if (strcmp(sel, "isFriend") == 0 || strcmp(sel, "isOnline") == 0) {
            return ret_u32(call, sel[3] == 'O' ? 1u : 0u);
        }
    }
    if (strcmp(cls, "NSError") == 0 && !is_class) {
        if (strcmp(sel, "localizedDescription") == 0 ||
            strcmp(sel, "description") == 0) {
            const QsHostObject *e = qs_foundation_find_host(f, call->receiver);
            char buf[160];
            buf[0] = '\0';
            if (e != NULL && e->bytes != NULL && e->len > 0u) {
                uint32_t n = e->len < sizeof buf - 1u
                                 ? e->len
                                 : (uint32_t)sizeof buf - 1u;
                memcpy(buf, e->bytes, n);
                buf[n] = '\0';
            }
            if (buf[0] == '\0') {
                snprintf(buf, sizeof buf,
                         "The Internet connection appears to be offline.");
            }
            return ret_string_buf(call, f, buf);
        }
        if (strcmp(sel, "code") == 0) {
            return ret_u32(call, (uint32_t)(int32_t)-1009);
        }
        if (strcmp(sel, "domain") == 0) {
            return ret_string_buf(call, f, "NSURLErrorDomain");
        }
        if (strcmp(sel, "userInfo") == 0) {
            return ret_u32(call, host_alloc_object(f, "NSDictionary"));
        }
    }
    if ((strcmp(cls, "UIBarButtonItem") == 0 ||
         strcmp(cls, "UIActivityIndicatorView") == 0) &&
        (strcmp(sel, "setEnabled:") == 0 ||
         strcmp(sel, "startAnimating") == 0 ||
         strcmp(sel, "stopAnimating") == 0 ||
         strcmp(sel, "setActivityIndicatorViewStyle:") == 0 ||
         strcmp(sel, "setHidesWhenStopped:") == 0 ||
         strcmp(sel, "setColor:") == 0)) {
        call->handled = 1;
        return QS_OK;
    }
    if (strcmp(cls, "UIPasteboard") == 0) {
        if (is_class && strcmp(sel, "pasteboardWithName:create:") == 0) {
            return ret_u32(call, shared_object(f, &f->pasteboard,
                                               "UIPasteboard"));
        }
        if (!is_class && strcmp(sel, "string") == 0) {
            const QsHostObject *e = qs_foundation_find_host(f, call->receiver);
            if (e != NULL && e->bytes != NULL && e->len > 0u) {
                return ret_u32(call, make_shadow_string(f, e->bytes, e->len));
            }
            return ret_string_buf(call, f, "");
        }
        if (!is_class && strcmp(sel, "setString:") == 0) {
            char tmp[1025];
            QsHostObject *e = qs_foundation_ensure_host(f, call->receiver,
                                                        "UIPasteboard");
            if (call_arg_str(f, call, 0, tmp, sizeof tmp) != NULL &&
                e != NULL) {
                (void)set_object_bytes(e, (const uint8_t *)tmp,
                                       (uint32_t)strlen(tmp));
            }
            call->handled = 1;
            return QS_OK;
        }
    }
    if (is_class && (strcmp(sel, "canSendMail") == 0 ||
                     strcmp(sel, "canSendText") == 0)) {
        call->handled = 1;
        call->cpu->r[0] = 0u;
        return QS_OK;
    }
    if (is_class) {
        if (strcmp(sel, "sharedApplication") == 0) {
            return ret_u32(call, shared_object(f, &f->application,
                                               "UIApplication"));
        }
        if (strcmp(sel, "currentDevice") == 0) {
            return ret_u32(call, shared_object(f, &f->device, "UIDevice"));
        }
        if (strcmp(sel, "mainScreen") == 0) {
            return ret_u32(call, shared_object(f, &f->screen, "UIScreen"));
        }
        if (strcmp(sel, "screens") == 0) {
            uint32_t screen = shared_object(f, &f->screen, "UIScreen");
            return ret_u32(call, make_array(f, &screen, 1u));
        }
        if (strcmp(sel, "defaultCenter") == 0) {
            return ret_u32(call, shared_object(f, &f->notification_center,
                                               "NSNotificationCenter"));
        }
        if (strcmp(sel, "standardUserDefaults") == 0) {
            return ret_u32(call, shared_object(f, &f->user_defaults,
                                               "NSUserDefaults"));
        }
    }
    if (strcmp(cls, "SKPaymentQueue") == 0) {
        if (is_class && strcmp(sel, "defaultQueue") == 0) {
            return ret_u32(call, 0u);
        }
        if (is_class && strcmp(sel, "canMakePayments") == 0) {
            return ret_u32(call, 0u);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "UIApplication") == 0) {
        if (strcmp(sel, "registerForRemoteNotificationTypes:") == 0 ||
            strcmp(sel, "registerForRemoteNotifications") == 0 ||
            strcmp(sel, "unregisterForRemoteNotifications") == 0) {
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "isRegisteredForRemoteNotifications") == 0) {
            return ret_u32(call, 0u);
        }
        if (strcmp(sel, "setDelegate:") == 0) {
            f->ui_delegate = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                call->kind, 0);
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "delegate") == 0) {
            return ret_u32(call, f->ui_delegate);
        }
        if (strcmp(sel, "keyWindow") == 0) {
            return ret_u32(call, f->key_window);
        }
        if (strcmp(sel, "windows") == 0) {
            uint32_t win = f->key_window;
            return ret_u32(call, make_array(f, &win, win != 0u ? 1u : 0u));
        }
        if (strcmp(sel, "statusBarOrientation") == 0) {
            return ret_u32(call, 3u);
        }
        if (strcmp(sel, "statusBarHidden") == 0 ||
            strcmp(sel, "isStatusBarHidden") == 0) {
            return ret_u32(call, 0u);
        }
        if (strcmp(sel, "statusBarFrame") == 0 ||
            strcmp(sel, "applicationFrame") == 0) {
            if (strcmp(sel, "applicationFrame") == 0) {
                return write_stret_rect(call, f, 0.0f, 0.0f, 480.0f, 320.0f);
            }
            return write_stret_rect(call, f, 0.0f, 0.0f, 480.0f, 20.0f);
        }
        if (strncmp(sel, "set", 3u) == 0 ||
            strcmp(sel, "beginIgnoringInteractionEvents") == 0 ||
            strcmp(sel, "endIgnoringInteractionEvents") == 0) {
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "canOpenURL:") == 0 || strcmp(sel, "openURL:") == 0 ||
            strcmp(sel, "idleTimerDisabled") == 0 ||
            strcmp(sel, "networkActivityIndicatorVisible") == 0 ||
            strcmp(sel, "ignoresInteractionEvents") == 0 ||
            strcmp(sel, "applicationIconBadgeNumber") == 0) {
            return ret_u32(call, 0u);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "UIDevice") == 0) {
        if (strcmp(sel, "name") == 0 || strcmp(sel, "model") == 0 ||
            strcmp(sel, "localizedModel") == 0) {
            return ret_string_buf(call, f, "iPhone");
        }
        if (strcmp(sel, "systemName") == 0) {
            return ret_string_buf(call, f, "iPhone OS");
        }
        if (strcmp(sel, "systemVersion") == 0) {
            return ret_string_buf(call, f, "7.0");
        }
        if (strcmp(sel, "orientation") == 0) {
            return ret_u32(call, 1u);
        }
        if (strcmp(sel, "batteryLevel") == 0) {
            return ret_f32(call, 1.0f);
        }
        if (strcmp(sel, "batteryState") == 0) {
            return ret_u32(call, 2u);
        }
        if (strcmp(sel, "proximityState") == 0 ||
            strcmp(sel, "userInterfaceIdiom") == 0 ||
            strcmp(sel, "isMultitaskingSupported") == 0) {
            return ret_u32(call, 0u);
        }
        if (strcmp(sel, "identifierForVendor") == 0) {
            uint32_t obj = host_alloc_object(f, "NSUUID");
            QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSUUID");
            if (e != NULL) {
                e->kind = QS_HOST_UUID;
                (void)set_object_bytes(
                    e,
                    (const uint8_t *)"00000000-0000-0000-0000-000000000000",
                    36u);
            }
            return ret_u32(call, obj);
        }
        if (strcmp(sel, "uniqueIdentifier") == 0 ||
            strcmp(sel, "identifierForVendorString") == 0) {
            return ret_string_buf(call, f,
                                  "00000000-0000-0000-0000-000000000000");
        }
        if (strcmp(sel, "compare:options:") == 0) {
            return ret_u32(call, 0u);
        }
        if (strncmp(sel, "beginGenerating", 15u) == 0 ||
            strncmp(sel, "endGenerating", 13u) == 0 ||
            strncmp(sel, "set", 3u) == 0) {
            call->handled = 1;
            return QS_OK;
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "ASIdentifierManager") == 0) {
        if (!is_class && strcmp(sel, "advertisingIdentifier") == 0) {
            uint32_t obj = host_alloc_object(f, "NSUUID");
            QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSUUID");
            if (e != NULL) {
                e->kind = QS_HOST_UUID;
                (void)set_object_bytes(
                    e,
                    (const uint8_t *)"00000000-0000-0000-0000-000000000000",
                    36u);
            }
            return ret_u32(call, obj);
        }
        if (!is_class && strcmp(sel, "isAdvertisingTrackingEnabled") == 0) {
            return ret_u32(call, 0u);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "ADClient") == 0) {
        if (is_class && strcmp(sel, "sharedClient") == 0) {
            return ret_u32(call, shared_object(f, &f->ad_client, "ADClient"));
        }
        if (!is_class &&
            strcmp(sel, "determineAppInstallationAttributionWithCompletionHandler:") == 0) {
            call->handled = 1;
            call->cpu->r[0] = 0u;
            return QS_OK;
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "CTTelephonyNetworkInfo") == 0) {
        if (!is_class &&
            (strcmp(sel, "subscriberCellularProvider") == 0 ||
             strcmp(sel, "currentRadioAccessTechnology") == 0 ||
             strcmp(sel, "subscriberCellularProviderDidUpdateNotifier") == 0)) {
            return ret_u32(call, 0u);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "CMMotionManager") == 0) {
        if (strcmp(sel, "isAccelerometerAvailable") == 0 ||
            strcmp(sel, "isAccelerometerActive") == 0 ||
            strcmp(sel, "accelerometerAvailable") == 0 ||
            strcmp(sel, "isGyroAvailable") == 0 ||
            strcmp(sel, "isGyroActive") == 0 ||
            strcmp(sel, "gyroAvailable") == 0 ||
            strcmp(sel, "isMagnetometerAvailable") == 0 ||
            strcmp(sel, "isMagnetometerActive") == 0 ||
            strcmp(sel, "isDeviceMotionAvailable") == 0 ||
            strcmp(sel, "isDeviceMotionActive") == 0) {
            return ret_u32(call,
                           strcmp(sel, "isAccelerometerAvailable") == 0 ||
                                   strcmp(sel, "accelerometerAvailable") == 0
                               ? 1u
                               : 0u);
        }
        if (strcmp(sel, "accelerometerData") == 0 ||
            strcmp(sel, "gyroData") == 0 ||
            strcmp(sel, "magnetometerData") == 0 ||
            strcmp(sel, "deviceMotion") == 0) {
            return ret_u32(call, 0u);
        }
        if (strcmp(sel, "startAccelerometerUpdates") == 0 ||
            strcmp(sel, "stopAccelerometerUpdates") == 0 ||
            strcmp(sel, "startGyroUpdates") == 0 ||
            strcmp(sel, "stopGyroUpdates") == 0 ||
            strcmp(sel, "startMagnetometerUpdates") == 0 ||
            strcmp(sel, "stopMagnetometerUpdates") == 0 ||
            strcmp(sel, "startDeviceMotionUpdates") == 0 ||
            strcmp(sel, "stopDeviceMotionUpdates") == 0 ||
            strcmp(sel, "setAccelerometerUpdateInterval:") == 0 ||
            strcmp(sel, "setGyroUpdateInterval:") == 0 ||
            strcmp(sel, "setMagnetometerUpdateInterval:") == 0 ||
            strcmp(sel, "setDeviceMotionUpdateInterval:") == 0) {
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "startAccelerometerUpdatesToQueue:withHandler:") == 0 ||
            strcmp(sel, "startGyroUpdatesToQueue:withHandler:") == 0 ||
            strcmp(sel, "startDeviceMotionUpdatesToQueue:withHandler:") == 0) {
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "accelerometerUpdateInterval") == 0 ||
            strcmp(sel, "gyroUpdateInterval") == 0 ||
            strcmp(sel, "deviceMotionUpdateInterval") == 0) {
            return ret_f64(call, 1.0 / 60.0);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "MPMusicPlayerController") == 0) {
        if (is_class && (strcmp(sel, "iPodMusicPlayer") == 0 ||
                         strcmp(sel, "applicationMusicPlayer") == 0 ||
                         strcmp(sel, "systemMusicPlayer") == 0)) {
            return ret_u32(call,
                           host_alloc_object(f, "MPMusicPlayerController"));
        }
        if (strcmp(sel, "beginGeneratingPlaybackNotifications") == 0 ||
            strcmp(sel, "endGeneratingPlaybackNotifications") == 0 ||
            strcmp(sel, "play") == 0 || strcmp(sel, "pause") == 0 ||
            strcmp(sel, "stop") == 0 ||
            strcmp(sel, "skipToNextItem") == 0 ||
            strcmp(sel, "skipToPreviousItem") == 0 ||
            strcmp(sel, "setVolume:") == 0 ||
            strcmp(sel, "setQueueWithQuery:") == 0 ||
            strcmp(sel, "setQueueWithItemCollection:") == 0 ||
            strcmp(sel, "setRepeatMode:") == 0 ||
            strcmp(sel, "setShuffleMode:") == 0 ||
            strcmp(sel, "setCurrentPlaybackTime:") == 0) {
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "playbackState") == 0 ||
            strcmp(sel, "indexOfNowPlayingItem") == 0 ||
            strcmp(sel, "numberOfItems") == 0 ||
            strcmp(sel, "nowPlayingItem") == 0 ||
            strcmp(sel, "currentPlaybackTime") == 0) {
            return ret_u32(call, 0u);
        }
        if (strcmp(sel, "volume") == 0) {
            return ret_f32(call, 1.0f);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "UIAccelerometer") == 0) {
        if (is_class && strcmp(sel, "sharedAccelerometer") == 0) {
            return ret_u32(call, shared_object(f, &f->accelerometer,
                                               "UIAccelerometer"));
        }
        if (strcmp(sel, "setDelegate:") == 0) {
            QsHostObject *e = qs_foundation_ensure_host(f, call->receiver,
                                                        "UIAccelerometer");
            if (e != NULL) {
                e->delegate = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                 call->kind, 0);
            }
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setUpdateInterval:") == 0) {
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "updateInterval") == 0) {
            return ret_f32(call, 0.1f);
        }
        if (strcmp(sel, "delegate") == 0) {
            const QsHostObject *e =
                qs_foundation_find_host(f, call->receiver);
            return ret_u32(call, e != NULL ? e->delegate : 0u);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "GCController") == 0) {
        if (is_class && strcmp(sel, "controllers") == 0) {
            return ret_u32(call, make_array(f, NULL, 0u));
        }
        if (is_class &&
            (strcmp(sel,
                    "startWirelessControllerDiscoveryWithCompletionHandler:") ==
                 0 ||
             strcmp(sel, "stopWirelessControllerDiscovery") == 0 ||
             strcmp(sel, "setShouldMonitorBackgroundEvents:") == 0)) {
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "vendorName") == 0 ||
            strcmp(sel, "productCategory") == 0 ||
            strcmp(sel, "playerIndex") == 0) {
            return ret_u32(call, 0u);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "UIScreen") == 0) {
        if (strcmp(sel, "bounds") == 0 || strcmp(sel, "nativeBounds") == 0) {
            return write_stret_rect(call, f, 0.0f, 0.0f, 320.0f, 480.0f);
        }
        if (strcmp(sel, "applicationFrame") == 0) {
            return write_stret_rect(call, f, 0.0f, 0.0f, 480.0f, 320.0f);
        }
        if (strcmp(sel, "scale") == 0 || strcmp(sel, "brightness") == 0 ||
            strcmp(sel, "nativeScale") == 0) {
            return ret_f32(call, 1.0f);
        }
        if (strcmp(sel, "availableModes") == 0 ||
            strcmp(sel, "mirroredScreen") == 0) {
            return ret_u32(call, strcmp(sel, "mirroredScreen") == 0
                                     ? 0u
                                     : make_array(f, NULL, 0u));
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "NSUUID") == 0) {
        return handle_uuid(f, call, is_class);
    }
    if (strcmp(cls, "NSRunLoop") == 0) {
        return handle_runloop(f, call, is_class);
    }
    if (strcmp(cls, "NSNotificationCenter") == 0) {
        if (strncmp(sel, "addObserver", 11u) == 0 ||
            strncmp(sel, "removeObserver", 14u) == 0 ||
            strcmp(sel, "postNotification:") == 0 ||
            strcmp(sel, "postNotificationName:object:") == 0 ||
            strcmp(sel, "postNotificationName:object:userInfo:") == 0) {
            call->handled = 1;
            return QS_OK;
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "NSUserDefaults") == 0) {
        char key[128];
        if (strcmp(sel, "objectForKey:") == 0 ||
            strcmp(sel, "stringForKey:") == 0 ||
            strcmp(sel, "arrayForKey:") == 0 ||
            strcmp(sel, "dictionaryForKey:") == 0) {
            call_arg_str(f, call, 0, key, sizeof key);
            return ret_u32(call, defaults_get(f, key));
        }
        if (strcmp(sel, "boolForKey:") == 0) {
            call_arg_str(f, call, 0, key, sizeof key);
            return ret_u32(call, defaults_get(f, key) != 0u ? 1u : 0u);
        }
        if (strcmp(sel, "integerForKey:") == 0) {
            call_arg_str(f, call, 0, key, sizeof key);
            return ret_u32(call, defaults_get(f, key));
        }
        if (strcmp(sel, "floatForKey:") == 0) {
            call_arg_str(f, call, 0, key, sizeof key);
            return ret_f32(call, (float)defaults_get(f, key));
        }
        if (strcmp(sel, "doubleForKey:") == 0) {
            call_arg_str(f, call, 0, key, sizeof key);
            return ret_f64(call, (double)defaults_get(f, key));
        }
        if (strcmp(sel, "setObject:forKey:") == 0 ||
            strcmp(sel, "setBool:forKey:") == 0 ||
            strcmp(sel, "setInteger:forKey:") == 0 ||
            strcmp(sel, "setFloat:forKey:") == 0 ||
            strcmp(sel, "setDouble:forKey:") == 0) {
            call_arg_str(f, call, 1, key, sizeof key);
            if (strcmp(sel, "setObject:forKey:") == 0) {
                uint32_t v = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                call->kind, 0);
                defaults_set(f, key, v);
            } else if (strcmp(sel, "setBool:forKey:") == 0) {
                uint32_t v = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                call->kind, 0);
                defaults_set(f, key, v != 0u ? 1u : 0u);
            } else if (strcmp(sel, "setFloat:forKey:") == 0 ||
                       strcmp(sel, "setDouble:forKey:") == 0) {
                uint32_t v = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                call->kind, 0);
                defaults_set(f, key, (uint32_t)(int32_t)f32_from_bits(v));
            } else {
                uint32_t v = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                call->kind, 0);
                defaults_set(f, key, v);
            }
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "removeObjectForKey:") == 0) {
            int idx;
            call_arg_str(f, call, 0, key, sizeof key);
            idx = defaults_find(f, key);
            if (idx >= 0) {
                free(f->defaults[idx].key);
                f->defaults[idx] = f->defaults[f->default_count - 1u];
                f->default_count--;
            }
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "synchronize") == 0 ||
            strcmp(sel, "registerDefaults:") == 0) {
            return ret_u32(call, 1u);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "NSThread") == 0) {
        if (strcmp(sel, "currentThread") == 0 ||
            strcmp(sel, "mainThread") == 0) {
            return ret_u32(call, host_alloc_object(f, "NSThread"));
        }
        if (strcmp(sel, "isMainThread") == 0) {
            return ret_u32(call, 1u);
        }
        if (strcmp(sel, "detachNewThreadSelector:toTarget:withObject:") == 0 ||
            strcmp(sel, "sleepForTimeInterval:") == 0 ||
            strcmp(sel, "sleepUntilDate:") == 0 || strcmp(sel, "cancel") == 0) {
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "isCancelled") == 0 || strcmp(sel, "isExecuting") == 0 ||
            strcmp(sel, "isFinished") == 0 || strcmp(sel, "stackSize") == 0) {
            return ret_u32(call, 0u);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "NSNull") == 0) {
        if (strcmp(sel, "null") == 0) {
            return ret_u32(call, host_alloc_object(f, "NSNull"));
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "NSDate") == 0) {
        if (strcmp(sel, "date") == 0 || strcmp(sel, "now") == 0 ||
            strcmp(sel, "dateWithTimeIntervalSinceNow:") == 0) {
            uint32_t obj = host_alloc_object(f, "NSDate");
            QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSDate");
            if (e != NULL) {
                e->scalar = (uint64_t)time(NULL);
            }
            return ret_u32(call, obj);
        }
        if (strcmp(sel, "dateWithTimeIntervalSince1970:") == 0) {
            uint32_t obj = host_alloc_object(f, "NSDate");
            QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSDate");
            if (e != NULL) {
                e->scalar = f64_from_bits(call->cpu->r[2], call->cpu->r[3]);
            }
            return ret_u32(call, obj);
        }
        if (strcmp(sel, "timeIntervalSinceNow") == 0) {
            const QsHostObject *e =
                qs_foundation_find_host(f, call->receiver);
            double now = (double)time(NULL);
            double t = e != NULL ? (double)e->scalar : now;
            return ret_f64(call, t > now ? t - now : now - t);
        }
        if (strcmp(sel, "timeIntervalSince1970") == 0) {
            const QsHostObject *e =
                qs_foundation_find_host(f, call->receiver);
            return ret_f64(call, e != NULL ? (double)e->scalar : 0.0);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "NSNumber") == 0) {
        if (is_class) {
            if (strcmp(sel, "numberWithBool:") == 0 ||
                strcmp(sel, "numberWithInt:") == 0 ||
                strcmp(sel, "numberWithInteger:") == 0 ||
                strcmp(sel, "numberWithUnsignedInteger:") == 0 ||
                strcmp(sel, "numberWithLong:") == 0 ||
                strcmp(sel, "numberWithUnsignedInt:") == 0) {
                return ret_u32(call,
                               make_number(f, call->cpu->r[2]));
            }
            if (strcmp(sel, "numberWithFloat:") == 0) {
                float v = f32_from_bits(call->cpu->r[2]);
                return ret_u32(call, make_number(f, (uint64_t)(int64_t)v));
            }
            return QS_ERR_NOT_FOUND;
        }
        {
            const QsHostObject *e =
                qs_foundation_find_host(f, call->receiver);
            uint64_t v = e != NULL ? e->scalar : 0u;
            if (strcmp(sel, "boolValue") == 0) {
                return ret_u32(call, v != 0u ? 1u : 0u);
            }
            if (strcmp(sel, "intValue") == 0 ||
                strcmp(sel, "integerValue") == 0 ||
                strcmp(sel, "unsignedIntValue") == 0 ||
                strcmp(sel, "longValue") == 0) {
                return ret_u32(call, (uint32_t)v);
            }
            if (strcmp(sel, "longLongValue") == 0 ||
                strcmp(sel, "unsignedLongLongValue") == 0) {
                return ret_u64(call, v);
            }
            if (strcmp(sel, "floatValue") == 0) {
                return ret_f32(call, (float)(int32_t)v);
            }
            if (strcmp(sel, "doubleValue") == 0) {
                return ret_f64(call, (double)(int32_t)v);
            }
            if (strcmp(sel, "isEqual:") == 0) {
                uint32_t other = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                    call->kind, 0);
                const QsHostObject *oe =
                    qs_foundation_find_host(f, other);
                return ret_u32(call, oe != NULL && oe->scalar == v ? 1u : 0u);
            }
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "NSLocale") == 0) {
        if (is_class && (strcmp(sel, "currentLocale") == 0 ||
                         strcmp(sel, "autoupdatingCurrentLocale") == 0 ||
                         strcmp(sel, "systemLocale") == 0)) {
            return ret_u32(call, host_alloc_object(f, "NSLocale"));
        }
        if (is_class && strcmp(sel, "preferredLanguages") == 0) {
            uint32_t item = make_string(f, "en-US");
            return ret_u32(call, make_array(f, &item, 1u));
        }
        if (strcmp(sel, "localeIdentifier") == 0) {
            return ret_string_buf(call, f, "en_US");
        }
        if (strcmp(sel, "objectForKey:") == 0) {
            return ret_u32(call, 0u);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "UIColor") == 0) {
        if (is_class && (strcmp(sel, "blackColor") == 0 ||
                         strcmp(sel, "whiteColor") == 0 ||
                         strcmp(sel, "clearColor") == 0 ||
                         strcmp(sel, "colorWithRed:green:blue:alpha:") == 0)) {
            return ret_u32(call, host_alloc_object(f, "UIColor"));
        }
        if (strcmp(sel, "setFill") == 0 || strcmp(sel, "setStroke") == 0) {
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "CGColor") == 0) {
            return ret_u32(call, host_alloc_object(f, "CGColor"));
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "UIFont") == 0) {
        if (is_class && (strcmp(sel, "systemFontOfSize:") == 0 ||
                         strcmp(sel, "boldSystemFontOfSize:") == 0 ||
                         strcmp(sel, "fontWithName:size:") == 0)) {
            return ret_u32(call, host_alloc_object(f, "UIFont"));
        }
        if (strcmp(sel, "pointSize") == 0 ||
            strcmp(sel, "lineHeight") == 0) {
            return ret_f32(call, 17.0f);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "UIImage") == 0) {
        if (is_class && (strcmp(sel, "imageNamed:") == 0 ||
                         strcmp(sel, "imageWithContentsOfFile:") == 0)) {
            return ret_u32(call, host_alloc_object(f, "UIImage"));
        }
        if (strcmp(sel, "size") == 0) {
            return write_stret_point(call, f, 0.0f, 0.0f);
        }
        if (strcmp(sel, "scale") == 0) {
            return ret_f32(call, 1.0f);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "EAGLContext") == 0) {
        if (is_class && (strcmp(sel, "alloc") == 0)) {
            return QS_ERR_NOT_FOUND;
        }
        if (is_class && strcmp(sel, "currentContext") == 0) {
            return ret_u32(call, f->current_context);
        }
        if (strcmp(sel, "initWithAPI:") == 0 ||
            strcmp(sel, "initWithAPI:sharegroup:") == 0 ||
            strcmp(sel, "init") == 0) {
            return ret_u32(call, call->receiver);
        }
        if (strcmp(sel, "setCurrentContext:") == 0) {
            f->current_context = call->cpu->r[2];
            call->cpu->r[0] = 1u;
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "API") == 0) {
            return ret_u32(call, 2u);
        }
        if (strcmp(sel, "createRenderbuffer") == 0 ||
            strcmp(sel, "createFramebuffer") == 0) {
            return ret_u32(call, 1u);
        }
        if (strcmp(sel, "renderbufferStorage:fromDrawable:") == 0) {
            if (f->drawable_storage != NULL) {
                (void)f->drawable_storage(f->drawable_storage_user,
                                          call->cpu->r[2]);
            }
            return ret_u32(call, 1u);
        }
        if (strcmp(sel, "presentRenderbuffer:") == 0) {
            f->present_calls++;
            return ret_u32(call, 1u);
        }
        if (strcmp(sel, "sharegroup") == 0) {
            return ret_u32(call, host_alloc_object(f, "EAGLSharegroup"));
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "NSTimer") == 0 || strcmp(cls, "CADisplayLink") == 0) {
        if (is_class && (strcmp(sel, "timerWithTimeInterval:target:selector:userInfo:repeats:") ==
                             0 ||
                         strcmp(sel, "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:") ==
                             0 ||
                         strcmp(sel, "displayLinkWithTarget:selector:") == 0)) {
            uint32_t obj = host_alloc_object(f, cls);
            QsHostObject *e = qs_foundation_ensure_host(f, obj, cls);
            int scheduled = strncmp(sel, "scheduledTimer", 14) == 0;
            if (e != NULL) {
                e->kind = QS_HOST_TIMER;
                e->flag = 1;
                e->selector_ptr = call->cpu->r[3];
                if (strcmp(cls, "NSTimer") == 0) {
                    /* NSTimeInterval (double) occupies r2:r3; target,
                     * selector, userInfo and repeats follow on the stack. */
                    e->target = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                   call->kind, 2);
                    e->selector_ptr = qs_objc_bridge_arg(
                        call->bridge, call->cpu, call->kind, 3);
                    e->timer_repeats =
                        qs_objc_bridge_arg(call->bridge, call->cpu,
                                           call->kind, 5) != 0u;
                } else {
                    e->target = call->cpu->r[2];
                    e->selector_ptr = call->cpu->r[3];
                    e->timer_interval_ms = 16u;
                    e->timer_repeats = 1;
                }
                if (strcmp(cls, "NSTimer") == 0) {
                    double interval = f64_double_from_bits(call->cpu->r[2],
                                                           call->cpu->r[3]);
                    if (interval > 0.0 && interval < 3600.0) {
                        e->timer_interval_ms =
                            (uint64_t)(interval * 1000.0 + 0.5);
                    } else if (interval <= 0.0) {
                        /* NSTimer treats a non-positive interval as
                         * "fire on the next run loop pass". */
                        e->timer_interval_ms = 0u;
                    } else {
                        e->timer_interval_ms = 3600000u;
                    }
                }
                e->timer_scheduled = scheduled ? 1 : 0;
                e->timer_due_ms = scheduled
                                      ? f->now_ms + e->timer_interval_ms
                                      : 0u;
                if (getenv("QS_TRACE_TIMERS") != NULL) {
                    char _s[QS_OBJC_MAX_SELECTOR];
                    _s[0] = '\0';
                    (void)qs_foundation_read_string(
                        f, e->selector_ptr != 0u ? e->selector_ptr
                                                 : call->cpu->r[3],
                        _s, sizeof _s);
                    uint32_t _a0 = qs_objc_bridge_arg(
                        call->bridge, call->cpu, call->kind, 0);
                    uint32_t _a1 = qs_objc_bridge_arg(
                        call->bridge, call->cpu, call->kind, 1);
                    uint32_t _a2 = qs_objc_bridge_arg(
                        call->bridge, call->cpu, call->kind, 2);
                    uint32_t _a3 = qs_objc_bridge_arg(
                        call->bridge, call->cpu, call->kind, 3);
                    fprintf(stderr,
                            "QS_TIMER_CREATE cls=%s sel=%s a0=0x%08x "
                            "a1=0x%08x a2=0x%08x a3=0x%08x target=0x%08x "
                            "selector_ptr=0x%08x selstr=[%s] interval=%u\n",
                            cls, sel, (unsigned)_a0, (unsigned)_a1,
                            (unsigned)_a2, (unsigned)_a3,
                            (unsigned)e->target, (unsigned)e->selector_ptr, _s,
                            (unsigned)e->timer_interval_ms);
                    fflush(stderr);
                }
            }
            return ret_u32(call, obj);
        }
        if (strcmp(sel, "invalidate") == 0) {
            QsHostObject *e = qs_foundation_ensure_host(f, call->receiver,
                                                        cls);
            if (e != NULL) {
                e->flag = 0;
            }
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "isValid") == 0) {
            const QsHostObject *e =
                qs_foundation_find_host(f, call->receiver);
            return ret_u32(call, e != NULL && e->flag ? 1u : 0u);
        }
        if (strcmp(sel, "addToRunLoop:forMode:") == 0) {
            QsHostObject *e = qs_foundation_ensure_host(f, call->receiver,
                                                        cls);
            if (e != NULL) {
                e->timer_scheduled = 1;
                if (e->timer_due_ms == 0u) {
                    e->timer_due_ms = f->now_ms + e->timer_interval_ms;
                }
            }
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setFrameInterval:") == 0) {
            QsHostObject *e = qs_foundation_ensure_host(f, call->receiver,
                                                        cls);
            if (e != NULL) {
                uint32_t frames = call->cpu->r[2] != 0u ? call->cpu->r[2] : 1u;
                e->timer_interval_ms = 16u * (uint64_t)frames;
            }
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setPaused:") == 0) {
            QsHostObject *e = qs_foundation_ensure_host(f, call->receiver,
                                                        cls);
            if (e != NULL) {
                e->hidden = call->cpu->r[2] != 0u;
            }
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "userInfo") == 0 || strcmp(sel, "fireDate") == 0) {
            return ret_u32(call, 0u);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "CALayer") == 0 || strcmp(cls, "CAEAGLLayer") == 0 ||
        strcmp(cls, "EAGLSharegroup") == 0) {
        if (is_class && strcmp(sel, "layer") == 0) {
            return ret_u32(call, host_alloc_object(f, "CALayer"));
        }
        if (strcmp(sel, "bounds") == 0 || strcmp(sel, "frame") == 0) {
            return write_stret_rect(call, f, 0.0f, 0.0f, 480.0f, 320.0f);
        }
        if (strcmp(sel, "contentsScale") == 0 ||
            strcmp(sel, "cornerRadius") == 0 ||
            strcmp(sel, "borderWidth") == 0) {
            return ret_f32(call, 1.0f);
        }
        if (strcmp(sel, "drawableProperties") == 0) {
            return ret_u32(call, 0u);
        }
        if (strncmp(sel, "set", 3u) == 0) {
            call->handled = 1;
            return QS_OK;
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "UITouch") == 0) {
        QsHostObject *e = qs_foundation_ensure_host(f, call->receiver,
                                                    "UITouch");
        if (e == NULL) {
            return QS_ERR_ARG;
        }
        if (strcmp(sel, "locationInView:") == 0 ||
            strcmp(sel, "previousLocationInView:") == 0) {
            return write_stret_point(call, f, e->touch_x, e->touch_y);
        }
        if (strcmp(sel, "phase") == 0) {
            return ret_u32(call, e->touch_phase);
        }
        if (strcmp(sel, "tapCount") == 0) {
            /* A synthesized single-finger touch stays one tap through the
             * whole began -> moved -> ended sequence (only a cancelled touch
             * has no tap). */
            return ret_u32(call, e->touch_phase == 4u ? 0u : 1u);
        }
        if (strcmp(sel, "view") == 0) {
            return ret_u32(call, e->view_obj);
        }
        if (strcmp(sel, "timestamp") == 0) {
            return ret_f32(call, (float)f->now_ms / 1000.0f);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (strcmp(cls, "UIEvent") == 0) {
        QsHostObject *e = qs_foundation_ensure_host(f, call->receiver,
                                                    "UIEvent");
        if (e == NULL) {
            return QS_ERR_ARG;
        }
        if (strcmp(sel, "allTouches") == 0) {
            return ret_u32(call, make_array(f, e->items, e->item_count));
        }
        if (strcmp(sel, "touchesForView:") == 0) {
            uint32_t view = qs_objc_bridge_arg(call->bridge, call->cpu,
                                               call->kind, 0);
            uint32_t filtered[16];
            uint32_t i, n = 0u;
            for (i = 0u; i < e->item_count && n < 16u; i++) {
                const QsHostObject *t =
                    qs_foundation_find_host(f, e->items[i]);
                if (t != NULL && t->view_obj == view) {
                    filtered[n++] = e->items[i];
                }
            }
            return ret_u32(call, make_array(f, filtered, n));
        }
        if (strcmp(sel, "type") == 0) {
            return ret_u32(call, 0u);
        }
        if (strcmp(sel, "timestamp") == 0) {
            return ret_f32(call, (float)f->now_ms / 1000.0f);
        }
        return QS_ERR_NOT_FOUND;
    }
    {
        const QsHostObject *existing_view =
            is_class ? NULL : qs_foundation_find_host(f, call->receiver);
        if (is_ui_view_class(cls) ||
            (existing_view != NULL && existing_view->kind == QS_HOST_VIEW)) {
            QsHostObject *e = qs_foundation_ensure_host(f, call->receiver,
                                                        cls);
            if (e == NULL) {
                return QS_ERR_NOMEM;
            }
            if (existing_view == NULL) {
                e->kind = QS_HOST_VIEW;
            }
        if (is_class) {
            if (strcmp(sel, "layerClass") == 0) {
                int idx = qs_objc_find_class_by_name(f->reg, "CAEAGLLayer");
                if (idx < 0) {
                    (void)qs_objc_ensure_host_class(f->reg, f->mem, f->heap,
                                                    "CAEAGLLayer");
                    idx = qs_objc_find_class_by_name(f->reg, "CAEAGLLayer");
                }
                return ret_u32(call, idx >= 0 &&
                                         qs_objc_class_at(f->reg, (uint32_t)idx)
                                                     ->class_va != 0u
                                     ? qs_objc_class_at(f->reg, (uint32_t)idx)
                                           ->class_va
                                     : 0u);
            }
            if (strcmp(sel, "appearance") == 0) {
                return ret_u32(call, host_alloc_object(f, "UIAppearance"));
            }
            return QS_ERR_NOT_FOUND;
        }
        if (strcmp(sel, "init") == 0 ||
            strncmp(sel, "initWithFrame", 13u) == 0 ||
            strcmp(sel, "initWithCoder:") == 0 ||
            strcmp(sel, "initWithNibName:bundle:") == 0) {
            return ret_u32(call, call->receiver);
        }
        if (strcmp(sel, "bounds") == 0 || strcmp(sel, "frame") == 0) {
            if (strcmp(sel, "bounds") == 0) {
                return write_stret_rect(call, f, 0.0f, 0.0f, e->frame_w,
                                        e->frame_h);
            }
            return write_stret_rect(call, f, e->frame_x, e->frame_y,
                                    e->frame_w, e->frame_h);
        }
        if (strcmp(sel, "setFrame:") == 0) {
            float x, y, w, h;
            read_arg_rect(call, f, &x, &y, &w, &h);
            e->frame_x = x;
            e->frame_y = y;
            e->frame_w = w;
            e->frame_h = h;
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setBounds:") == 0) {
            float x, y, w, h;
            read_arg_rect(call, f, &x, &y, &w, &h);
            (void)x;
            (void)y;
            e->frame_w = w;
            e->frame_h = h;
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "center") == 0) {
            return write_stret_point(call, f, e->frame_x + e->frame_w / 2.0f,
                                     e->frame_y + e->frame_h / 2.0f);
        }
        if (strcmp(sel, "setCenter:") == 0) {
            float x, y;
            read_arg_point(call, f, &x, &y);
            e->frame_x = x - e->frame_w / 2.0f;
            e->frame_y = y - e->frame_h / 2.0f;
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setAlpha:") == 0) {
            e->alpha = f32_from_bits(call->cpu->r[2]);
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setHidden:") == 0) {
            e->hidden = call->cpu->r[2] != 0u;
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setUserInteractionEnabled:") == 0) {
            e->user_interaction = call->cpu->r[2] != 0u;
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setTag:") == 0) {
            e->tag = call->cpu->r[2];
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setNextResponder:") == 0) {
            e->responder_next = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                   call->kind, 0);
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "becomeFirstResponder") == 0) {
            f->first_responder = call->receiver;
            return ret_u32(call, 1u);
        }
        if (strcmp(sel, "resignFirstResponder") == 0) {
            uint32_t ok = f->first_responder == call->receiver ? 1u : 0u;
            if (ok) {
                f->first_responder = 0u;
            }
            return ret_u32(call, ok);
        }
        if (strcmp(sel, "nextResponder") == 0) {
            uint32_t next = e->responder_next;
            if (next == 0u && e->parent != 0u) {
                next = e->parent;
            }
            return ret_u32(call, next);
        }
        if (strcmp(sel, "transform") == 0) {
            uint32_t dest = call->cpu->r[0];
            if (call->kind == QS_OBJC_MSG_SEND_STRET && dest != 0u) {
                put_f32(f, dest, 1.0f);
                put_f32(f, dest + 4u, 0.0f);
                put_f32(f, dest + 8u, 0.0f);
                put_f32(f, dest + 12u, 1.0f);
                put_f32(f, dest + 16u, 0.0f);
                put_f32(f, dest + 20u, 0.0f);
                call->handled = 1;
                return QS_OK;
            }
            return QS_ERR_NOT_FOUND;
        }
        if (strcmp(sel, "alpha") == 0) {
            return ret_f32(call, e->alpha);
        }
        if (strcmp(sel, "contentScaleFactor") == 0) {
            return ret_f32(call, 1.0f);
        }
        if (strcmp(sel, "isHidden") == 0 ||
            strcmp(sel, "isUserInteractionEnabled") == 0) {
            return ret_u32(call, strcmp(sel, "isHidden") == 0
                                      ? (uint32_t)(e->hidden != 0)
                                      : (uint32_t)(e->user_interaction != 0));
        }
        if (strcmp(sel, "isOpaque") == 0 ||
            strcmp(sel, "clipsToBounds") == 0 ||
            strcmp(sel, "canBecomeFirstResponder") == 0) {
            return ret_u32(call, 1u);
        }
        if (strcmp(sel, "isFirstResponder") == 0) {
            return ret_u32(call, f->first_responder == call->receiver ? 1u
                                                                       : 0u);
        }
        if (strcmp(sel, "tag") == 0) {
            return ret_u32(call, e->tag);
        }
        if (strcmp(sel, "autoresizingMask") == 0 ||
            strcmp(sel, "isAnimating") == 0 ||
            strcmp(sel, "isHighlighted") == 0 ||
            strcmp(sel, "isSelected") == 0) {
            return ret_u32(call, 0u);
        }
        if (strcmp(sel, "layer") == 0) {
            if (e->layer_obj == 0u) {
                e->layer_obj = host_alloc_object(f, "CAEAGLLayer");
            }
            return ret_u32(call, e->layer_obj);
        }
        if (strcmp(sel, "view") == 0) {
            return ret_u32(call, e->view_obj);
        }
        if (strcmp(sel, "rootViewController") == 0) {
            return ret_u32(call,
                           e->root_vc != 0u ? e->root_vc : f->root_vc);
        }
        if (strcmp(sel, "window") == 0) {
            return ret_u32(call,
                           e->window_obj != 0u ? e->window_obj : f->key_window);
        }
        if (strcmp(sel, "superview") == 0) {
            return ret_u32(call, e->parent);
        }
        if (strcmp(sel, "subviews") == 0) {
            return ret_u32(call, make_array(f, e->items, e->item_count));
        }
        if (strcmp(sel, "addSubview:") == 0) {
            uint32_t child = qs_objc_bridge_arg(call->bridge, call->cpu,
                                                call->kind, 0);
            QsHostObject *ce;
            (void)items_push(e, child);
            ce = qs_foundation_ensure_host(f, child, "UIView");
            if (ce != NULL) {
                ce->parent = call->receiver;
                ce->window_obj =
                    f->key_window != 0u ? f->key_window : call->receiver;
            }
            mark_layout(f, child);
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "removeFromSuperview") == 0) {
            if (e->parent != 0u) {
                QsHostObject *pe = qs_foundation_ensure_host(f, e->parent,
                                                             "UIView");
                if (pe != NULL) {
                    uint32_t i;
                    for (i = 0u; i < pe->item_count;) {
                        if (pe->items[i] == call->receiver) {
                            memmove(&pe->items[i], &pe->items[i + 1u],
                                    (size_t)(pe->item_count - i - 1u) *
                                        sizeof *pe->items);
                            pe->item_count--;
                        } else {
                            i++;
                        }
                    }
                }
                e->parent = 0u;
            }
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setView:") == 0) {
            uint32_t view = qs_objc_bridge_arg(call->bridge, call->cpu,
                                               call->kind, 0);
            QsHostObject *ve;
            e->view_obj = view;
            ve = qs_foundation_ensure_host(f, view, "UIView");
            if (ve != NULL) {
                ve->root_vc = call->receiver;
            }
            mark_layout(f, view);
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setRootViewController:") == 0) {
            uint32_t root = qs_objc_bridge_arg(call->bridge, call->cpu,
                                               call->kind, 0);
            const QsHostObject *re;
            e->root_vc = root;
            f->root_vc = root;
            mark_layout(f, root);
            re = qs_foundation_find_host(f, root);
            if (re != NULL && re->view_obj != 0u) {
                mark_layout(f, re->view_obj);
            }
            attach_root_view_to_window(f, call->receiver, root);
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "makeKeyAndVisible") == 0 ||
            strcmp(sel, "makeKeyWindow") == 0) {
            const QsHostObject *re;
            f->key_window = call->receiver;
            e->window_obj = call->receiver;
            mark_layout(f, call->receiver);
            re = qs_foundation_find_host(f, f->root_vc);
            if (re != NULL && re->view_obj != 0u) {
                mark_layout(f, re->view_obj);
            }
            attach_root_view_to_window(f, call->receiver, f->root_vc);
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "setNeedsLayout") == 0 ||
            strcmp(sel, "layoutIfNeeded") == 0 ||
            strcmp(sel, "setNeedsDisplay") == 0 ||
            strcmp(sel, "setNeedsDisplayInRect:") == 0) {
            mark_layout(f, call->receiver);
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "sizeThatFits:") == 0) {
            return write_stret_point(call, f, 0.0f, 0.0f);
        }
        if (strcmp(sel, "sizeToFit") == 0 ||
            strcmp(sel, "layoutIfNeeded") == 0 ||
            strcmp(sel, "setNeedsLayout") == 0 ||
            strcmp(sel, "setNeedsDisplay") == 0 ||
            strcmp(sel, "removeFromSuperview") == 0 ||
            strcmp(sel, "bringSubviewToFront:") == 0 ||
            strcmp(sel, "sendSubviewToBack:") == 0 ||
            strcmp(sel, "layoutSubviews") == 0 ||
            strcmp(sel, "setNeedsDisplay") == 0) {
            call->handled = 1;
            return QS_OK;
        }
        if (strcmp(sel, "backgroundColor") == 0 ||
            strcmp(sel, "textColor") == 0 || strcmp(sel, "font") == 0 ||
            strcmp(sel, "titleLabel") == 0 ||
            strcmp(sel, "imageView") == 0 || strcmp(sel, "textLabel") == 0 ||
            strcmp(sel, "detailTextLabel") == 0 ||
            strcmp(sel, "screen") == 0) {
            return ret_u32(call, 0u);
        }
        if (strcmp(sel, "pointInside:withEvent:") == 0) {
            float x, y;
            uint32_t inside;
            read_arg_point(call, f, &x, &y);
            inside = x >= 0.0f && y >= 0.0f && x < e->frame_w &&
                     y < e->frame_h;
            return ret_u32(call, inside);
        }
        if (strcmp(sel, "hitTest:withEvent:") == 0) {
            float x, y;
            uint32_t hit;
            read_arg_point(call, f, &x, &y);
            hit = hit_test_local(f, call->receiver, x, y);
            return ret_u32(call, hit);
        }
        if (strncmp(sel, "set", 3u) == 0 && sel[strlen(sel) - 1u] == ':') {
            call->handled = 1;
            return QS_OK;
        }
        return QS_ERR_NOT_FOUND;
    }
    }
    return QS_ERR_NOT_FOUND;
}

int qs_foundation_host_hook(void *user, QsObjcHostCall *call) {
    QsFoundation *f = (QsFoundation *)user;
    const QsObjcClass *cls;
    const char *cls_name;
    const char *sel;
    QsHostObject *entry;
    int st;
    if (f == NULL || call == NULL || call->selector == NULL) {
        return QS_ERR_ARG;
    }
    f->host_messages++;
    sel = call->selector;
    cls = fallback_class(f->reg, call->cls_idx);
    cls_name = cls != NULL ? cls->name : "";
    /* A CFString constant used directly as a receiver gets a lazy shadow
     * host entry with the constant bytes. */
    if (!call->is_class) {
        const uint8_t *lazy_data = NULL;
        uint32_t lazy_len = 0u;
        if (cfstring_bytes(f, call->receiver, &lazy_data, &lazy_len) ==
            QS_OK) {
            entry = qs_foundation_ensure_host(f, call->receiver, "NSString");
            if (entry != NULL) {
                entry->kind = QS_HOST_STRING;
                (void)set_object_bytes(entry, lazy_data, lazy_len);
            }
        }
    }
    st = QS_ERR_NOT_FOUND;
    if (strcmp(cls_name, "NSString") == 0 ||
        strcmp(cls_name, "NSMutableString") == 0) {
        st = handle_string(f, call, call->is_class);
    } else if (strcmp(cls_name, "NSArray") == 0 ||
               strcmp(cls_name, "NSMutableArray") == 0) {
        st = handle_array(f, call, call->is_class);
    } else if (strcmp(cls_name, "NSDictionary") == 0 ||
               strcmp(cls_name, "NSMutableDictionary") == 0) {
        st = handle_dict(f, call, call->is_class);
    } else if (strcmp(cls_name, "NSData") == 0 ||
               strcmp(cls_name, "NSMutableData") == 0) {
        st = handle_data(f, call, call->is_class);
    } else if (strcmp(cls_name, "NSURL") == 0) {
        st = handle_url(f, call, call->is_class);
    } else if (strcmp(cls_name, "NSBundle") == 0) {
        st = handle_bundle(f, call, call->is_class);
    } else if (strcmp(cls_name, "NSFileManager") == 0) {
        st = handle_filemanager(f, call, call->is_class);
    } else if (strcmp(cls_name, "NSRunLoop") == 0) {
        st = handle_runloop(f, call, call->is_class);
    } else if (strcmp(cls_name, "NSUUID") == 0 ||
               strcmp(cls_name, "CFUUID") == 0) {
        st = handle_uuid(f, call, call->is_class);
    } else {
        st = handle_ui_callbacks(f, call, call->is_class);
    }
    if (!call->handled && !qs_objc_bridge_selector_is_generic(sel)) {
        const char *trace = getenv("QS_TRACE_SELECTORS");
        if (trace != NULL && trace[0] != '\0') {
            fprintf(stderr,
                    "QS_MISSING_SELECTOR %s -%s receiver=0x%08x is_class=%d "
                    "lr=0x%08x st=%d\n",
                    cls_name[0] != '\0' ? cls_name : "?",
                    sel != NULL ? sel : "?", (unsigned)call->receiver,
                    call->is_class, (unsigned)call->cpu->r[14], st);
            fflush(stderr);
        }
        f->missing_selectors++;
        snprintf(f->last_missing, sizeof f->last_missing, "%s -%s",
                 cls_name[0] != '\0' ? cls_name : "?",
                 sel != NULL ? sel : "?");
    }
    return st;
}

/* --------------------------------------------------------- import shims */

static int shim_cfbundle_get_main_bundle(void *user, QsCpu *cpu,
                                         QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = shared_object(f, &f->main_bundle, "NSBundle");
    if (cpu->r[0] != 0u) {
        QsHostObject *e =
            qs_foundation_ensure_host(f, cpu->r[0], "NSBundle");
        if (e != NULL) {
            e->kind = QS_HOST_BUNDLE;
            (void)set_object_bytes(e, (const uint8_t *)QS_VFS_BUNDLE_PREFIX,
                                   (uint32_t)strlen(QS_VFS_BUNDLE_PREFIX));
        }
    }
    return QS_OK;
}

static int shim_cfbundle_copy_bundle_url(void *user, QsCpu *cpu,
                                         QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    {
        uint32_t obj = host_alloc_object(f, "NSURL");
        QsHostObject *e = qs_foundation_ensure_host(f, obj, "NSURL");
        if (e != NULL) {
            e->kind = QS_HOST_URL;
            (void)set_object_bytes(e, (const uint8_t *)QS_VFS_BUNDLE_PREFIX,
                                   (uint32_t)strlen(QS_VFS_BUNDLE_PREFIX));
        }
        cpu->r[0] = obj;
    }
    return QS_OK;
}

static int shim_cfbundle_get_value(void *user, QsCpu *cpu,
                                   QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    char key[128];
    (void)mem;
    f->import_calls++;
    if (qs_foundation_read_string(f, cpu->r[1], key, sizeof key) != QS_OK ||
        key[0] == '\0') {
        snprintf(key, sizeof key, "%s", "CFBundleVersion");
    }
    if (strcmp(key, "CFBundleIdentifier") == 0) {
        cpu->r[0] = make_string(f, "com.gameloft.gangstar4");
    } else if (strcmp(key, "CFBundleVersion") == 0 ||
               strcmp(key, "CFBundleShortVersionString") == 0) {
        cpu->r[0] = make_string(f, "1.6.1");
    } else if (strcmp(key, "CFBundleExecutable") == 0 ||
               strcmp(key, "CFBundleName") == 0) {
        cpu->r[0] = make_string(f, "gangstar4");
    } else if (strcmp(key, "MinimumOSVersion") == 0) {
        cpu->r[0] = make_string(f, "6.0");
    } else {
        cpu->r[0] = 0u;
    }
    return QS_OK;
}

static int shim_cfurl_copy_fs_path(void *user, QsCpu *cpu,
                                   QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    const uint8_t *data = NULL;
    uint32_t len = 0u;
    (void)mem;
    f->import_calls++;
    if (extract_bytes(f, cpu->r[0], &data, &len) != QS_OK) {
        cpu->r[0] = make_string(f, "");
        return QS_OK;
    }
    cpu->r[0] = make_shadow_string(f, data, len);
    return QS_OK;
}

static int shim_cfstring_get_cstring(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    const uint8_t *data = NULL;
    uint32_t len = 0u, buf = cpu->r[1], size = cpu->r[2];
    uint32_t encoding = cpu->r[3];
    (void)mem;
    f->import_calls++;
    (void)encoding;
    if (extract_bytes(f, cpu->r[0], &data, &len) != QS_OK) {
        data = (const uint8_t *)"";
        len = 0u;
    }
    if (buf == 0u || size < len + 1u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (len > 0u) {
        (void)qs_mem_write(f->mem, buf, data, len);
    }
    (void)qs_mem_write8(f->mem, buf + len, 0u);
    cpu->r[0] = 1u;
    return QS_OK;
}

static void put_uuid_string(char out[37], uint32_t n) {
    snprintf(out, 37, "00000000-0000-0000-%04X-%04X%08X", (unsigned)(n & 0xFFFFu),
             (unsigned)((n >> 16) & 0xFFFFu), (unsigned)n);
}

static int shim_cfuuid_create(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    uint32_t obj;
    QsHostObject *e;
    char text[37];
    (void)mem;
    f->import_calls++;
    f->uuid_counter++;
    put_uuid_string(text, f->uuid_counter);
    obj = host_alloc_object(f, "CFUUID");
    e = qs_foundation_ensure_host(f, obj, "CFUUID");
    if (e != NULL) {
        e->kind = QS_HOST_UUID;
        (void)set_object_bytes(e, (const uint8_t *)text,
                               (uint32_t)strlen(text));
    }
    cpu->r[0] = obj;
    return QS_OK;
}

static int shim_cfuuid_create_string(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    const QsHostObject *e;
    (void)mem;
    f->import_calls++;
    e = qs_foundation_find_host(f, cpu->r[1]);
    if (e == NULL && cpu->r[1] != 0u) {
        e = qs_foundation_find_host(f, cpu->r[0]);
    }
    if (e != NULL && e->bytes != NULL && e->len > 0u) {
        cpu->r[0] = make_shadow_string(f, e->bytes, e->len);
    } else {
        cpu->r[0] = make_string(f, "");
    }
    return QS_OK;
}

static int shim_cf_release(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)cpu;
    (void)mem;
    f->import_calls++;
    return QS_OK;
}

static int shim_cf_retain(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    /* CFRetain returns its argument in r0 (already there). */
    (void)cpu;
    return QS_OK;
}

static int shim_cfstring_encoding_convert(void *user, QsCpu *cpu,
                                          QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    /* NSStringEncoding conversion: return NSUTF8StringEncoding (4). */
    cpu->r[0] = 4u;
    return QS_OK;
}

static int shim_cfstring_compare(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    char a[513], b[513];
    (void)mem;
    f->import_calls++;
    (void)qs_foundation_read_string(f, cpu->r[0], a, sizeof a);
    (void)qs_foundation_read_string(f, cpu->r[1], b, sizeof b);
    cpu->r[0] = (uint32_t)(int32_t)strcmp(a, b);
    return QS_OK;
}

static int shim_cfdict_contains(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    const QsHostObject *d = qs_foundation_find_host(f, cpu->r[0]);
    uint32_t i;
    (void)mem;
    f->import_calls++;
    if (d != NULL && d->kind == QS_HOST_DICT) {
        for (i = 0u; i + 1u < d->item_count; i += 2u) {
            if (d->items[i] == cpu->r[1]) {
                cpu->r[0] = 1u;
                return QS_OK;
            }
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cfdict_get_value(void *user, QsCpu *cpu,
                                 QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    const QsHostObject *d = qs_foundation_find_host(f, cpu->r[0]);
    uint32_t i;
    (void)mem;
    f->import_calls++;
    if (d != NULL && d->kind == QS_HOST_DICT) {
        for (i = 0u; i + 1u < d->item_count; i += 2u) {
            if (d->items[i] == cpu->r[1]) {
                cpu->r[0] = d->items[i + 1u];
                return QS_OK;
            }
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cfarray_count(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    const QsHostObject *a = qs_foundation_find_host(f, cpu->r[0]);
    (void)mem;
    f->import_calls++;
    cpu->r[0] = a != NULL && a->kind == QS_HOST_ARRAY ? a->item_count : 0u;
    return QS_OK;
}

static int shim_cfarray_get(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    const QsHostObject *a = qs_foundation_find_host(f, cpu->r[0]);
    (void)mem;
    f->import_calls++;
    cpu->r[0] = a != NULL && a->kind == QS_HOST_ARRAY && cpu->r[1] < a->item_count
                    ? a->items[cpu->r[1]]
                    : 0u;
    return QS_OK;
}

static int shim_nshomedirectory(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = make_string(f, "/var/mobile");
    return QS_OK;
}

static int shim_nstemporarydirectory(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = make_string(f, "/var/mobile/tmp");
    return QS_OK;
}

static int shim_nssearchpath(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    uint32_t dir = cpu->r[0];
    uint32_t items[2];
    uint32_t n = 0u;
    (void)mem;
    f->import_calls++;
    switch (dir) {
    case 1u: /* NSDocumentDirectory */
        items[n++] = make_string(f, "/var/mobile/Documents");
        break;
    case 2u: /* NSLibraryDirectory */
        items[n++] = make_string(f, "/var/mobile/Library");
        items[n++] = make_string(f, "/var/mobile/Documents");
        break;
    case 9u: /* NSCachesDirectory */
        items[n++] = make_string(f, "/var/mobile/Library/Caches");
        items[n++] = make_string(f, "/var/mobile/Documents");
        break;
    default:
        items[n++] = make_string(f, "/var/mobile/Documents");
        items[n++] = make_string(f, "/var/mobile/Library/Caches");
        break;
    }
    cpu->r[0] = make_array(f, items, n);
    return QS_OK;
}

static int shim_cn_copy_supported_interfaces(void *user, QsCpu *cpu,
                                             QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cn_copy_network_info(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_sc_reach_create(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    uint32_t obj = host_alloc_object(f, "SCNetworkReachability");
    (void)mem;
    f->import_calls++;
    if (cpu->r[1] != 0u && obj != 0u) {
        put_u32(f, cpu->r[1], obj);
    }
    cpu->r[0] = 1u;
    return QS_OK;
}

static int shim_sc_reach_set_cb(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)cpu;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = 1u;
    return QS_OK;
}

static int shim_sc_reach_flags(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    if (cpu->r[1] != 0u) {
        put_u32(f, cpu->r[1], 0u);
    }
    cpu->r[0] = 1u;
    return QS_OK;
}

static int shim_sc_reach_schedule(void *user, QsCpu *cpu,
                                  QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)cpu;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = 1u;
    return QS_OK;
}

static int shim_null_zero(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_null_one(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = 1u;
    return QS_OK;
}

static int shim_dyld_image_count(void *user, QsCpu *cpu,
                                 QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = 1u;
    return QS_OK;
}

static int shim_dyld_get_image_header(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = f->image_text_va;
    return QS_OK;
}

static int shim_dyld_get_image_name(void *user, QsCpu *cpu,
                                    QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    char path[QS_VFS_PATH_MAX];
    int err = 0;
    (void)mem;
    f->import_calls++;
    if (f->dyld_name_va == 0u && f->heap != NULL) {
        snprintf(path, sizeof path, "%s/gangstar4", QS_VFS_BUNDLE_PREFIX);
        f->dyld_name_va =
            qs_heap_alloc(f->heap, (uint32_t)strlen(path) + 1u, 1u, &err);
        if (f->dyld_name_va != 0u) {
            (void)qs_mem_write(f->mem, f->dyld_name_va,
                               (const uint8_t *)path,
                               (uint32_t)strlen(path) + 1u);
        }
    }
    cpu->r[0] = f->dyld_name_va;
    return QS_OK;
}

static int shim_nslog(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    const uint8_t *data = NULL;
    uint32_t len = 0u;
    (void)mem;
    f->import_calls++;
    if (extract_bytes(f, cpu->r[0], &data, &len) == QS_OK) {
        uint32_t n = len < sizeof f->last_log - 1u ? len : sizeof f->last_log - 1u;
        memcpy(f->last_log, data, n);
        f->last_log[n] = '\0';
        if (getenv("QS_TRACE_LOG") != NULL) {
            fprintf(stderr, "[NSLog] %s\n", f->last_log);
            fflush(stderr);
        }
    }
    return QS_OK;
}

static int shim_cf_absolute_time(void *user, QsCpu *cpu,
                                 QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    double t = (double)time(NULL) - 978307200.0; /* CF epoch 2001-01-01 */
    uint64_t bits;
    (void)mem;
    f->import_calls++;
    memcpy(&bits, &t, sizeof bits);
    cpu->r[0] = (uint32_t)(bits & 0xFFFFFFFFu);
    cpu->r[1] = (uint32_t)(bits >> 32);
    return QS_OK;
}

static int shim_cfrunloop_get_current(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = shared_object(f, &f->runloop, "NSRunLoop");
    return QS_OK;
}

static int shim_cfrunloop_add_source(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    (void)qs_foundation_add_runloop_source(f, 2, cpu->r[1], NULL);
    cpu->r[0] = 1u;
    return QS_OK;
}

static int shim_cfrunloop_stop(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)cpu;
    (void)mem;
    f->import_calls++;
    f->runloop_stopped = 1;
    cpu->r[0] = 1u;
    return QS_OK;
}

static uint32_t guest_alloc_cstr(QsFoundation *f, const char *text) {
    int err = 0;
    uint32_t addr;
    if (f == NULL || f->heap == NULL || text == NULL) {
        return 0u;
    }
    addr = qs_heap_alloc(f->heap, (uint32_t)strlen(text) + 1u, 1u, &err);
    if (addr == 0u) {
        return 0u;
    }
    if (qs_mem_write(f->mem, addr, (const uint8_t *)text,
                     (uint32_t)strlen(text) + 1u) != QS_OK) {
        return 0u;
    }
    return addr;
}

static int class_index_for_object(QsFoundation *f, uint32_t obj) {
    const QsHostObject *e = qs_foundation_find_host(f, obj);
    uint32_t isa = 0u;
    if (obj == 0u) {
        return -1;
    }
    if (e != NULL) {
        int idx = qs_objc_find_class_by_name(f->reg, e->cls);
        if (idx >= 0) {
            return idx;
        }
    }
    if (qs_mem_read32(f->mem, obj, &isa) == QS_OK && isa != 0u) {
        return qs_objc_find_class_by_va(f->reg, isa & ~1u);
    }
    return -1;
}

int qs_foundation_pump_run_loop(QsFoundation *f, QsCpu *cpu, uint64_t now_ms,
                                uint32_t max_fires, uint32_t *fired_out) {
    uint32_t fired = 0u;
    if (fired_out != NULL) {
        *fired_out = 0u;
    }
    if (f == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    f->now_ms = now_ms;
    if (!f->became_active) {
        uint32_t imp = 0u;
        int idx;
        f->became_active = 1;
        idx = class_index_for_object(f, f->ui_delegate);
        if (idx >= 0) {
            imp = qs_objc_lookup_method_from_index(
                f->reg, idx, "applicationDidBecomeActive:", 0);
        }
        if (imp != 0u) {
            uint32_t sel = guest_alloc_cstr(f,
                                             "applicationDidBecomeActive:");
            cpu->r[0] = f->ui_delegate;
            cpu->r[1] = sel;
            cpu->r[2] = f->application;
            cpu->r[3] = 0u;
            cpu->r[15] = imp & ~1u;
            if (fired_out != NULL) {
                *fired_out = 1u;
            }
            return QS_REDIRECT;
        }
    }
    if (f->pending_count > 0u &&
        (max_fires == 0u || fired < max_fires)) {
        QsPendingCallback pc = f->pending[0];
        char sel_name[QS_OBJC_MAX_SELECTOR];
        int idx;
        uint32_t imp = 0u;
        memmove(&f->pending[0], &f->pending[1],
                (size_t)(f->pending_count - 1u) * sizeof f->pending[0]);
        f->pending_count--;
        if (pc.is_block) {
            const char *tcls = getenv("QS_TRACE_CLS");
            if (tcls != NULL && tcls[0] != '\0') {
                fprintf(stderr,
                        "QS_BLOCK_INVOKE block=0x%08x invoke=0x%08x "
                        "a0=0x%08x a1=0x%08x\n",
                        (unsigned)pc.target, (unsigned)pc.selector,
                        (unsigned)pc.arg0, (unsigned)pc.arg1);
                fflush(stderr);
            }
            cpu->r[0] = pc.target;
            cpu->r[1] = pc.arg0;
            cpu->r[2] = pc.arg1;
            cpu->r[3] = 0u;
            cpu->r[15] = pc.selector & ~1u;
            if (fired_out != NULL) {
                *fired_out = 1u;
            }
            return QS_REDIRECT;
        }
        if (pc.selector != 0u &&
            qs_foundation_read_string(f, pc.selector, sel_name,
                                      sizeof sel_name) == QS_OK &&
            sel_name[0] != '\0') {
            idx = class_index_for_object(f, pc.target);
            if (idx >= 0) {
                imp = qs_objc_lookup_method_from_index(f->reg, idx,
                                                       sel_name, 0);
            }
            if (getenv("QS_TRACE_NET") != NULL) {
                fprintf(stderr,
                        "QS_NET fire target=0x%08x sel=%s idx=%d imp=0x%08x\n",
                        (unsigned)pc.target, sel_name, idx, (unsigned)imp);
                fflush(stderr);
            }
            if (imp != 0u) {
                cpu->r[0] = pc.target;
                cpu->r[1] = pc.selector;
                cpu->r[2] = pc.arg0;
                cpu->r[3] = pc.arg1;
                cpu->r[15] = imp & ~1u;
                if (fired_out != NULL) {
                    *fired_out = 1u;
                }
                return QS_REDIRECT;
            }
        }
    }
    while (f->layout_count > 0u &&
           (max_fires == 0u || fired < max_fires)) {
        uint32_t view = f->layout_pending[0];
        uint32_t imp = 0u;
        int idx;
        memmove(&f->layout_pending[0], &f->layout_pending[1],
                (size_t)(f->layout_count - 1u) * sizeof f->layout_pending[0]);
        f->layout_count--;
        if (view == 0u) {
            continue;
        }
        idx = class_index_for_object(f, view);
        if (idx >= 0) {
            imp = qs_objc_lookup_method_from_index(f->reg, idx,
                                                   "layoutSubviews", 0);
        }
        if (imp == 0u) {
            continue;
        }
        cpu->r[0] = view;
        cpu->r[1] = guest_alloc_cstr(f, "layoutSubviews");
        cpu->r[2] = 0u;
        cpu->r[3] = 0u;
        cpu->r[15] = imp & ~1u;
        fired++;
        if (fired_out != NULL) {
            *fired_out = fired;
        }
        return QS_REDIRECT;
    }
    if (max_fires == 0u || fired < max_fires) {
        uint32_t tfired = 0u;
        int st = qs_foundation_pump_timers(f, cpu, now_ms, 1u, &tfired);
        fired += tfired;
        if (fired_out != NULL) {
            *fired_out = fired;
        }
        if (st != QS_OK) {
            return st;
        }
    }
    if (fired_out != NULL) {
        *fired_out = fired;
    }
    return QS_OK;
}

int qs_foundation_deliver_touch(QsFoundation *f, QsCpu *cpu, float x, float y,
                                uint32_t phase) {
    return qs_foundation_deliver_touch_slot(f, cpu, x, y, phase, 0u);
}

int qs_foundation_deliver_touch_slot(QsFoundation *f, QsCpu *cpu, float x,
                                     float y, uint32_t phase, uint32_t slot) {
    static const char *selectors[4] = {
        "touchesBegan:withEvent:", "touchesMoved:withEvent:",
        "touchesEnded:withEvent:", "touchesCancelled:withEvent:"
    };
    uint32_t root = 0u;
    uint32_t hit = 0u;
    uint32_t touch;
    uint32_t event;
    uint32_t touches;
    QsHostObject *te;
    int idx;
    uint32_t imp;
    const char *sel_name;
    uint32_t sel_ptr;
    uint32_t i;
    if (f == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    if (slot >= QS_FOUNDATION_MAX_TOUCHES) {
        return QS_ERR_ARG;
    }
    if (phase > 3u) {
        phase = 2u;
    }
    if (f->key_window != 0u) {
        root = f->key_window;
    } else {
        for (i = 0u; i < f->object_count; i++) {
            const QsHostObject *e = &f->objects[i];
            if (e->kind == QS_HOST_VIEW && e->parent == 0u) {
                if (root == 0u || strcmp(e->cls, "UIWindow") == 0) {
                    root = e->obj;
                }
            }
        }
    }
    if (root == 0u) {
        return QS_OK;
    }
    if (qs_foundation_hit_test(f, root, x, y, &hit) != QS_OK) {
        return QS_OK;
    }
    if (hit == 0u && phase != 0u && f->touch_targets[slot] != 0u) {
        /* A touch that began on a view keeps that view as its target even
         * when the pointer moves outside the view's bounds. */
        QsHostObject *ae = qs_foundation_ensure_host(f, f->active_touches[slot], NULL);
        hit = ae != NULL ? ae->view_obj : f->touch_targets[slot];
    }
    if (hit == 0u) {
        return QS_OK;
    }
    touch = f->active_touches[slot];
    if (phase == 0u || touch == 0u) {
        touch = qs_foundation_make_touch(f, x, y, phase, hit);
        if (phase == 0u) {
            f->active_touches[slot] = touch;
            f->touch_targets[slot] = hit;
            f->touch_last_x[slot] = x;
            f->touch_last_y[slot] = y;
        }
    } else {
        /* UIKit reuses the same UITouch object for the whole began -> moved ->
         * ended sequence. The game's input manager matches active touches by
         * this identity; a fresh object on ended drops the touch-up event. */
        QsHostObject *ae = qs_foundation_ensure_host(f, touch, "UITouch");
        if (ae != NULL) {
            ae->touch_prev_x = ae->touch_x;
            ae->touch_prev_y = ae->touch_y;
            ae->touch_x = x;
            ae->touch_y = y;
            ae->touch_phase = uikit_touch_phase(phase);
            ae->scalar = phase;
            ae->view_obj = hit;
        }
        f->touch_last_x[slot] = x;
        f->touch_last_y[slot] = y;
    }
    event = qs_foundation_make_event(f, touch);
    {
        QsHostObject *ev = qs_foundation_ensure_host(f, event, NULL);
        if (ev != NULL) {
            for (i = 0u; i < QS_FOUNDATION_MAX_TOUCHES; i++) {
                if (i != slot && f->active_touches[i] != 0u &&
                    f->active_touches[i] != touch) {
                    (void)items_push(ev, f->active_touches[i]);
                }
            }
        }
    }
    touches = make_array(f, &touch, touch != 0u ? 1u : 0u);
    f->touches_delivered++;
    f->last_touch_target = hit;
    f->last_touch_phase = phase;
    f->last_touch_x = x;
    f->last_touch_y = y;
    f->last_touch_object = touch;
    if (phase == 2u || phase == 3u) {
        f->active_touches[slot] = 0u;
        f->touch_targets[slot] = 0u;
    }
    f->active_touch = f->active_touches[0];
    te = qs_foundation_ensure_host(f, hit, NULL);
    if (te != NULL) {
        te->window_obj = f->key_window;
    }
    idx = class_index_for_object(f, hit);
    sel_name = selectors[phase];
    imp = idx >= 0
              ? qs_objc_lookup_method_from_index(f->reg, idx, sel_name, 0)
              : 0u;
    if (getenv("QS_TRACE_TOUCH") != NULL) {
        const QsObjcClass *hc = idx >= 0
                                    ? qs_objc_class_at(f->reg, (uint32_t)idx)
                                    : NULL;
        uint32_t iv_off = 0u;
        uint8_t iv_byte = 0u;
        (void)qs_mem_read32(f->mem, 0x00ec8dbcu, &iv_off);
        if (iv_off < 0x10000u) (void)qs_mem_read(f->mem, hit + iv_off, &iv_byte, 1u);
        fprintf(stderr,
                "QS_TOUCH_DISPATCH phase=%u hit=0x%08x cls=%s sel=%s imp=0x%08x iv=%08x flg=%u\n",
                (unsigned)phase, (unsigned)hit,
                hc != NULL ? hc->name : "?", sel_name, (unsigned)imp,
                (unsigned)iv_off, (unsigned)iv_byte);
        fflush(stderr);
    }
    if (imp == 0u) {
        return QS_OK;
    }
    sel_ptr = guest_alloc_cstr(f, sel_name);
    cpu->r[0] = hit;
    cpu->r[1] = sel_ptr;
    cpu->r[2] = touches;
    cpu->r[3] = event;
    cpu->r[15] = imp & ~1u;
    return QS_REDIRECT;
}

int qs_foundation_pump_timers(QsFoundation *f, QsCpu *cpu, uint64_t now_ms,
                              uint32_t max_fires, uint32_t *fired_out) {
    uint32_t fired = 0u;
    uint32_t i;
    if (fired_out != NULL) {
        *fired_out = 0u;
    }
    if (f == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    f->now_ms = now_ms;
    for (i = 0u; i < f->object_count; i++) {
        QsHostObject *e = &f->objects[i];
        char sel_name[QS_OBJC_MAX_SELECTOR];
        int idx;
        uint32_t imp;
        if (e->kind != QS_HOST_TIMER || !e->flag || !e->timer_scheduled ||
            e->hidden) {
            continue;
        }
        if (e->timer_due_ms > now_ms) {
            continue;
        }
        if (max_fires != 0u && fired >= max_fires) {
            break;
        }
        if (e->timer_repeats) {
            e->timer_due_ms = now_ms +
                              (e->timer_interval_ms != 0u
                                   ? e->timer_interval_ms
                                   : 1u);
        } else {
            /* A non-repeating timer invalidates itself as it fires. */
            e->flag = 0;
            e->timer_scheduled = 0;
            e->timer_due_ms = 0u;
        }
        f->timer_fires++;
        fired++;
        if (e->target == 0u || e->selector_ptr == 0u) {
            continue;
        }
        if (qs_foundation_read_string(f, e->selector_ptr, sel_name,
                                      sizeof sel_name) != QS_OK ||
            sel_name[0] == '\0') {
            continue;
        }
        idx = class_index_for_object(f, e->target);
        imp = idx >= 0
                  ? qs_objc_lookup_method_from_index(f->reg, idx, sel_name, 0)
                  : 0u;
        if (imp == 0u) {
            continue;
        }
        if (getenv("QS_TRACE_TIMERS") != NULL && f->timer_fires <= 8u) {
            fprintf(stderr,
                    "QS_TIMER_FIRE target=0x%08x timer=0x%08x sel=[%s] "
                    "imp=0x%08x now=%llu\n",
                    (unsigned)e->target, (unsigned)e->obj, sel_name,
                    (unsigned)imp, (unsigned long long)now_ms);
            fflush(stderr);
        }
        cpu->r[0] = e->target;
        cpu->r[1] = e->selector_ptr;
        cpu->r[2] = e->obj;
        cpu->r[3] = 0u;
        cpu->r[15] = imp & ~1u;
        if (fired_out != NULL) {
            *fired_out = fired;
        }
        return QS_REDIRECT;
    }
    if (fired_out != NULL) {
        *fired_out = fired;
    }
    return QS_OK;
}

void qs_foundation_set_guest_call(
    QsFoundation *f,
    int (*fn)(void *user, uint32_t entry, const uint32_t *args,
              uint32_t nargs, uint32_t *result),
    void *user) {
    if (f == NULL) {
        return;
    }
    f->guest_call = fn;
    f->guest_call_user = user;
}

void qs_foundation_set_drawable_storage(
    QsFoundation *f, int (*fn)(void *user, uint32_t target), void *user) {
    if (f == NULL) {
        return;
    }
    f->drawable_storage = fn;
    f->drawable_storage_user = user;
}

/* UIApplicationMain: allocate the delegate from r3 class name, then redirect
 * to application:didFinishLaunchingWithOptions: or
 * applicationDidFinishLaunching: with LR = return address. */
static int shim_uiapplicationmain(void *user, QsCpu *cpu,
                                  QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    char name[QS_OBJC_MAX_NAME];
    int idx;
    const QsObjcClass *cls;
    uint32_t delegate_obj;
    uint32_t imp;
    uint32_t sel_ptr;
    uint32_t ret;
    (void)mem;
    f->import_calls++;
    if (qs_foundation_read_string(f, cpu->r[3], name, sizeof name) != QS_OK ||
        name[0] == '\0') {
        snprintf(name, sizeof name, "%s", "GameDelegate");
    }
    idx = qs_objc_find_class_by_name(f->reg, name);
    if (idx < 0) {
        if (qs_objc_ensure_host_class(f->reg, f->mem, f->heap, name) != QS_OK) {
            cpu->r[0] = 0u;
            return QS_OK;
        }
        idx = qs_objc_find_class_by_name(f->reg, name);
    }
    if (idx < 0) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    cls = qs_objc_class_at(f->reg, (uint32_t)idx);
    {
        int err = 0;
        uint32_t size = cls != NULL && cls->instance_size > 0x40u
                            ? cls->instance_size
                            : 0x40u;
        delegate_obj = qs_heap_alloc(f->heap, size, 8u, &err);
        if (delegate_obj == 0u || cls == NULL || cls->class_va == 0u) {
            cpu->r[0] = 0u;
            return QS_OK;
        }
        (void)qs_mem_write32(f->mem, delegate_obj, cls->class_va);
    }
    if (f->guest_call != NULL) {
        uint32_t init_imp =
            qs_objc_lookup_method_from_index(f->reg, idx, "init", 0);
        if (init_imp != 0u) {
            uint32_t args[1];
            uint32_t result = 0u;
            int cst;
            args[0] = delegate_obj;
            cst = f->guest_call(f->guest_call_user, init_imp, args, 1u,
                                &result);
            if (cst != QS_OK) {
                cpu->r[0] = 0u;
                return cst;
            }
            if (result != 0u) {
                delegate_obj = result;
            }
        }
    }
    f->ui_delegate = delegate_obj;
    f->application = shared_object(f, &f->application, "UIApplication");
    imp = qs_objc_lookup_method_from_index(
        f->reg, idx, "application:didFinishLaunchingWithOptions:", 0);
    if (imp != 0u) {
        sel_ptr =
            guest_alloc_cstr(f, "application:didFinishLaunchingWithOptions:");
    } else {
        imp = qs_objc_lookup_method_from_index(
            f->reg, idx, "applicationDidFinishLaunching:", 0);
        sel_ptr = guest_alloc_cstr(f, "applicationDidFinishLaunching:");
    }
    if (imp == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    ret = cpu->r[14] & ~1u;
    cpu->r[0] = delegate_obj;
    cpu->r[1] = sel_ptr;
    cpu->r[2] = f->application;
    cpu->r[3] = 0u;
    cpu->r[14] = ret;
    cpu->r[15] = imp & ~1u;
    return QS_REDIRECT;
}

static int shim_nsstring_from_class(void *user, QsCpu *cpu,
                                    QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    uint32_t addr = cpu->r[0];
    int idx;
    (void)mem;
    f->import_calls++;
    idx = qs_objc_find_class_by_va(f->reg, addr);
    if (idx >= 0) {
        const QsObjcClass *cls = qs_objc_class_at(f->reg, (uint32_t)idx);
        cpu->r[0] = make_string(f, cls != NULL ? cls->name : "");
        return QS_OK;
    }
    {
        QsObjcClass *cls;
        uint32_t isa = 0u;
        if (qs_mem_read32(f->mem, addr, &isa) == QS_OK) {
            idx = qs_objc_find_class_by_va(f->reg, isa);
        }
        cls = idx >= 0 ? qs_objc_class_at(f->reg, (uint32_t)idx) : NULL;
        cpu->r[0] = make_string(f, cls != NULL ? cls->name : "");
    }
    return QS_OK;
}

static int shim_nsclass_from_string(void *user, QsCpu *cpu,
                                    QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    char name[QS_OBJC_MAX_NAME];
    int idx;
    (void)mem;
    f->import_calls++;
    if (qs_foundation_read_string(f, cpu->r[0], name, sizeof name) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    idx = qs_objc_find_class_by_name(f->reg, name);
    cpu->r[0] = idx >= 0 ? qs_objc_class_at(f->reg, (uint32_t)idx)->class_va
                         : 0u;
    if (getenv("QS_TRACE_CLASS") != NULL) {
        fprintf(stderr, "QS_CLASS name=%s -> 0x%08x\n", name,
                (unsigned)cpu->r[0]);
        fflush(stderr);
    }
    return QS_OK;
}

/* CoreGraphics geometry (softfp wrappers matching the reference runtime). */
static int shim_cg_rect_apply_affine(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    uint32_t dest = cpu->r[0];
    uint32_t sp = cpu->r[13];
    float x = f32_from_bits(cpu->r[1]);
    float y = f32_from_bits(cpu->r[2]);
    float w = f32_from_bits(cpu->r[3]);
    float h, t[6];
    uint32_t word = 0;
    int i;
    float xs[4], ys[4], min_x, max_x, min_y, max_y;
    (void)mem;
    f->import_calls++;
    (void)qs_mem_read32(f->mem, sp, &word);
    h = f32_from_bits(word);
    for (i = 0; i < 6; i++) {
        (void)qs_mem_read32(f->mem, (sp + 4u + 4u * (uint32_t)i) & 0xFFFFFFFFu,
                            &word);
        t[i] = f32_from_bits(word);
    }
    xs[0] = t[0] * x + t[2] * y + t[4];
    ys[0] = t[1] * x + t[3] * y + t[5];
    xs[1] = t[0] * (x + w) + t[2] * y + t[4];
    ys[1] = t[1] * (x + w) + t[3] * y + t[5];
    xs[2] = t[0] * x + t[2] * (y + h) + t[4];
    ys[2] = t[1] * x + t[3] * (y + h) + t[5];
    xs[3] = t[0] * (x + w) + t[2] * (y + h) + t[4];
    ys[3] = t[1] * (x + w) + t[3] * (y + h) + t[5];
    min_x = max_x = xs[0];
    min_y = max_y = ys[0];
    for (i = 1; i < 4; i++) {
        if (xs[i] < min_x) min_x = xs[i];
        if (xs[i] > max_x) max_x = xs[i];
        if (ys[i] < min_y) min_y = ys[i];
        if (ys[i] > max_y) max_y = ys[i];
    }
    if (dest != 0u) {
        put_f32(f, dest, min_x);
        put_f32(f, dest + 4u, min_y);
        put_f32(f, dest + 8u, max_x - min_x);
        put_f32(f, dest + 12u, max_y - min_y);
    }
    return QS_OK;
}

static int shim_cg_rect_get_width(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = cpu->r[2];
    return QS_OK;
}

static int shim_cg_rect_get_height(void *user, QsCpu *cpu,
                                   QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = cpu->r[3];
    return QS_OK;
}

static int shim_cg_rect_get_min_x(void *user, QsCpu *cpu,
                                  QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)cpu;
    (void)mem;
    f->import_calls++;
    return QS_OK;
}

static int shim_cg_rect_get_min_y(void *user, QsCpu *cpu,
                                  QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = cpu->r[1];
    return QS_OK;
}

static int shim_cg_rect_get_max_x(void *user, QsCpu *cpu,
                                  QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = bits_from_f32(f32_from_bits(cpu->r[0]) +
                              f32_from_bits(cpu->r[2]));
    return QS_OK;
}

static int shim_cg_rect_get_max_y(void *user, QsCpu *cpu,
                                  QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = bits_from_f32(f32_from_bits(cpu->r[1]) +
                              f32_from_bits(cpu->r[3]));
    return QS_OK;
}

static int shim_cg_rect_get_mid_x(void *user, QsCpu *cpu,
                                  QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = bits_from_f32(f32_from_bits(cpu->r[0]) +
                              f32_from_bits(cpu->r[2]) / 2.0f);
    return QS_OK;
}

static int shim_cg_rect_get_mid_y(void *user, QsCpu *cpu,
                                  QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    (void)mem;
    f->import_calls++;
    cpu->r[0] = bits_from_f32(f32_from_bits(cpu->r[1]) +
                              f32_from_bits(cpu->r[3]) / 2.0f);
    return QS_OK;
}

static int cg_rect_edges(QsFoundation *f, QsCpu *cpu, float *x, float *y,
                         float *w, float *h, float *dx, float *dy) {
    uint32_t sp = cpu->r[13];
    uint32_t word = 0;
    *x = f32_from_bits(cpu->r[1]);
    *y = f32_from_bits(cpu->r[2]);
    *w = f32_from_bits(cpu->r[3]);
    (void)qs_mem_read32(f->mem, sp, &word);
    *h = f32_from_bits(word);
    (void)qs_mem_read32(f->mem, (sp + 4u) & 0xFFFFFFFFu, &word);
    *dx = f32_from_bits(word);
    (void)qs_mem_read32(f->mem, (sp + 8u) & 0xFFFFFFFFu, &word);
    *dy = f32_from_bits(word);
    return QS_OK;
}

static int shim_cg_rect_inset(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    float x, y, w, h, dx, dy;
    uint32_t dest = cpu->r[0];
    (void)mem;
    f->import_calls++;
    (void)cg_rect_edges(f, cpu, &x, &y, &w, &h, &dx, &dy);
    if (dest != 0u) {
        put_f32(f, dest, x + dx);
        put_f32(f, dest + 4u, y + dy);
        put_f32(f, dest + 8u, w - 2.0f * dx);
        put_f32(f, dest + 12u, h - 2.0f * dy);
    }
    return QS_OK;
}

static int shim_cg_rect_offset(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)user;
    float x, y, w, h, dx, dy;
    uint32_t dest = cpu->r[0];
    (void)mem;
    f->import_calls++;
    (void)cg_rect_edges(f, cpu, &x, &y, &w, &h, &dx, &dy);
    if (dest != 0u) {
        put_f32(f, dest, x + dx);
        put_f32(f, dest + 4u, y + dy);
        put_f32(f, dest + 8u, w);
        put_f32(f, dest + 12u, h);
    }
    return QS_OK;
}

/* --------------------------------------------------------- lifecycle */

int qs_foundation_init(QsFoundation *f, QsObjcBridge *br, QsObjcRegistry *reg,
                       QsGuestMemory *mem, QsHeap *heap, QsVfs *vfs,
                       const QsLoadedImage *image) {
    static const char *classes[] = {
        "NSObject",      "NSString",          "NSMutableString",
        "NSArray",       "NSMutableArray",    "NSDictionary",
        "NSMutableDictionary", "NSData",      "NSMutableData",
        "NSURL",         "NSBundle",          "NSNumber",
        "NSUUID",        "CFUUID",            "NSRunLoop",
        "NSFileManager", "NSUserDefaults",    "NSNotificationCenter",
        "NSThread",      "NSNull",            "NSDate",
        "NSLocale",      "NSTimer",           "CADisplayLink",
        "UIColor",       "UIFont",            "UIImage",
        "UIApplication", "UIDevice",          "UIScreen",
        "UIView",        "UIWindow",          "UIViewController",
        "UIResponder",   "UIEvent",           "UITouch",
        "CALayer",       "CAEAGLLayer",       "EAGLContext",
        "EAGLSharegroup", "SCNetworkReachability", "NSThread",
        "GameDelegate",  "AppDelegate",       "GenericGLView",
        "ASIdentifierManager", "ADClient",     "CTTelephonyNetworkInfo"
    };
    size_t i;
    if (f == NULL || br == NULL || reg == NULL || mem == NULL || heap == NULL) {
        return QS_ERR_ARG;
    }
    memset(f, 0, sizeof *f);
    f->bridge = br;
    f->reg = reg;
    f->mem = mem;
    f->heap = heap;
    f->vfs = vfs;
    f->image = image;
    if (image != NULL) {
        for (i = 0u; i < image->section_count; i++) {
            if (strcmp(image->sections[i].sectname, "__cfstring") == 0) {
                f->cfstring_va = image->sections[i].addr;
                f->cfstring_size = image->sections[i].size;
            }
        }
        for (i = 0u; i < image->segment_count; i++) {
            if (strcmp(image->segments[i].name, "__TEXT") == 0) {
                f->image_text_va = image->segments[i].vmaddr;
            }
        }
    }
    for (i = 0u; i < sizeof classes / sizeof classes[0]; i++) {
        int st = qs_objc_ensure_host_class(reg, mem, heap, classes[i]);
        if (st != QS_OK) {
            return st;
        }
    }
    qs_objc_bridge_set_cfstring_range(br, f->cfstring_va, f->cfstring_size);
    qs_objc_bridge_set_host_hook(br, qs_foundation_host_hook, f);
    return QS_OK;
}

void qs_foundation_destroy(QsFoundation *f) {
    uint32_t i;
    if (f == NULL) {
        return;
    }
    for (i = 0u; i < f->object_count; i++) {
        free(f->objects[i].bytes);
        free(f->objects[i].items);
    }
    free(f->objects);
    for (i = 0u; i < f->default_count; i++) {
        free(f->defaults[i].key);
    }
    free(f->defaults);
    free(f->scratch);
    for (i = 0u; i < f->block_copy_count; i++) {
        qs_objc_bridge_block_release(f->bridge, f->block_copies[i]);
    }
    memset(f, 0, sizeof *f);
}

int qs_foundation_register_imports(QsImportBridge *b, QsFoundation *f) {
    struct {
        const char *name;
        QsImportFn fn;
    } table[] = {
        {"_CFBundleGetMainBundle", shim_cfbundle_get_main_bundle},
        {"_CFBundleCopyBundleURL", shim_cfbundle_copy_bundle_url},
        {"_CFBundleGetValueForInfoDictionaryKey", shim_cfbundle_get_value},
        {"_CFURLCopyFileSystemPath", shim_cfurl_copy_fs_path},
        {"_CFStringGetCString", shim_cfstring_get_cstring},
        {"_CFUUIDCreate", shim_cfuuid_create},
        {"_CFUUIDCreateString", shim_cfuuid_create_string},
        {"_CFRelease", shim_cf_release},
        {"_CFRetain", shim_cf_retain},
        {"_CFStringConvertEncodingToNSStringEncoding",
         shim_cfstring_encoding_convert},
        {"_CFStringConvertIANACharSetNameToEncoding",
         shim_cfstring_encoding_convert},
        {"_CFStringCompare", shim_cfstring_compare},
        {"_CFDictionaryContainsKey", shim_cfdict_contains},
        {"_CFDictionaryGetValue", shim_cfdict_get_value},
        {"_CFArrayGetCount", shim_cfarray_count},
        {"_CFArrayGetValueAtIndex", shim_cfarray_get},
        {"_NSHomeDirectory", shim_nshomedirectory},
        {"_NSTemporaryDirectory", shim_nstemporarydirectory},
        {"_NSSearchPathForDirectoriesInDomains", shim_nssearchpath},
        {"_CNCopySupportedInterfaces", shim_cn_copy_supported_interfaces},
        {"_CNCopyCurrentNetworkInfo", shim_cn_copy_network_info},
        {"_SCNetworkReachabilityCreateWithName", shim_sc_reach_create},
        {"_SCNetworkReachabilityCreateWithAddress", shim_sc_reach_create},
        {"_SCNetworkReachabilitySetCallback", shim_sc_reach_set_cb},
        {"_SCNetworkReachabilityGetFlags", shim_sc_reach_flags},
        {"_SCNetworkReachabilityScheduleWithRunLoop", shim_sc_reach_schedule},
        {"_SCNetworkReachabilityUnscheduleFromRunLoop", shim_sc_reach_schedule},
        {"_CFNetworkCopySystemProxySettings", shim_null_zero},
        {"_CFNetworkCopyProxiesForURL", shim_null_zero},
        {"_CFHTTPMessageCreateRequest", shim_null_zero},
        {"_NSLog", shim_nslog},
        {"_dyld_image_count", shim_dyld_image_count},
        {"_dyld_get_image_header", shim_dyld_get_image_header},
        {"_dyld_get_image_name", shim_dyld_get_image_name},
        {"__dyld_image_count", shim_dyld_image_count},
        {"__dyld_get_image_header", shim_dyld_get_image_header},
        {"__dyld_get_image_name", shim_dyld_get_image_name},
        {"_CFNetworkCopyProxiesForAutoConfigurationScript", shim_null_zero},
        {"_dlopen", shim_null_zero},
        {"_dlsym", shim_null_zero},
        {"_dlclose", shim_null_zero},
        {"_CFRunLoopGetCurrent", shim_cfrunloop_get_current},
        {"_CFRunLoopAddSource", shim_cfrunloop_add_source},
        {"_CFRunLoopRun", shim_null_one},
        {"_CFRunLoopRunInMode", shim_null_one},
        {"_CFRunLoopSourceCreate", shim_null_zero},
        {"_CFRunLoopStop", shim_cfrunloop_stop},
        {"_CFAbsoluteTimeGetCurrent", shim_cf_absolute_time},
        {"_UIApplicationMain", shim_uiapplicationmain},
        {"_NSStringFromClass", shim_nsstring_from_class},
        {"_NSClassFromString", shim_nsclass_from_string},
        {"_CGRectApplyAffineTransform", shim_cg_rect_apply_affine},
        {"_CGRectGetWidth", shim_cg_rect_get_width},
        {"_CGRectGetHeight", shim_cg_rect_get_height},
        {"_CGRectGetMinX", shim_cg_rect_get_min_x},
        {"_CGRectGetMinY", shim_cg_rect_get_min_y},
        {"_CGRectGetMaxX", shim_cg_rect_get_max_x},
        {"_CGRectGetMaxY", shim_cg_rect_get_max_y},
        {"_CGRectGetMidX", shim_cg_rect_get_mid_x},
        {"_CGRectGetMidY", shim_cg_rect_get_mid_y},
        {"_CGRectInset", shim_cg_rect_inset},
        {"_CGRectOffset", shim_cg_rect_offset},
    };
    size_t i;
    if (b == NULL || f == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < sizeof table / sizeof table[0]; i++) {
        int st = qs_import_register(b, table[i].name, table[i].fn, f);
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}
