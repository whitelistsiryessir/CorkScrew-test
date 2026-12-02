#include <jni.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "lua.h"
#include "lualib.h"
#include "luacode.h"

#define DEF_PW 900
#define DEF_PH 600
#define LAND_W 64
#define LAND_H 84
#define PORT_W 92
#define PORT_H 45
#define SIDE_W 300
#define TAB_H 130
#define TAB_ANIM 250
#define BS 110
#define BTN_PAD 20
#define PRESS_SCALE 0.92f
#define TAB_ICON 56
#define TITLE_ICON 48

#define ACCENT 0x2196F3u
#define GLOW_K 7
#define GLOW_STEP 2
#define GLOW_ALPHA 0x1E

#define RUN_SECS 3
#define MEM_LIMIT (64u * 1024u * 1024u)
#define OUT_CAP 65536
#define OUT_LIMIT (OUT_CAP - 64)
#define CON_MAX 30000
#define CON_KEEP 20000
#define GUT_MAX 9999
#define BOOT_FADE 600

#define LP  "android/view/WindowManager$LayoutParams"
#define LL  "android/widget/LinearLayout"
#define FL  "android/widget/FrameLayout"
#define TV  "android/widget/TextView"
#define VW  "android/view/View"
#define VG  "android/view/ViewGroup"
#define GD  "android/graphics/drawable/GradientDrawable"
#define VPA "android/view/ViewPropertyAnimator"
#define CTXC "android/content/Context"
#define CTX "(Landroid/content/Context;)V"
#define DRAGSIG "(Landroid/view/WindowManager;Landroid/view/WindowManager$LayoutParams;Landroid/view/View;)V"

static jobject g_wm, g_ctx, g_btn, g_panel, g_blp, g_plp, g_area, g_hl, g_edit, g_con, g_gut;
static jobject g_pages[3];
static int g_started = 0, g_open = 0, g_attached = 0, g_closing = 0;
static int g_pivx = 0, g_pivy = 0, g_pw = DEF_PW, g_ph = DEF_PH, g_tab = 1;
static int g_lines = 1;
static int g_fade = 1;
static JavaVM *g_vm = nullptr;

static const unsigned char HOME_PNG[] = { #include "home_png.inc" };
static const unsigned char NOTEPAD_PNG[] = { #include "notepad_png.inc" };
static const unsigned char CORKSCREW_PNG[] = { #include "corkscrew_png.inc" };
static const unsigned char CONSOLE_PNG[] = { #include "console_png.inc" };

/* ------------------------------------------------------------------ JNI helpers */
static int vcall(JNIEnv *env, jobject o, const char *cls, const char *name, const char *sig, ...) {
    jclass c = env->FindClass(cls);
    jmethodID m = c ? env->GetMethodID(c, name, sig) : nullptr;
    if (c) env->DeleteLocalRef(c);
    if (!m) { env->ExceptionClear(); return 0; }
    va_list a; va_start(a, sig);
    env->CallVoidMethodV(o, m, a);
    va_end(a);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return 0; }
    return 1;
}
static jobject ocall(JNIEnv *env, jobject o, const char *cls, const char *name, const char *sig, ...) {
    jclass c = env->FindClass(cls);
    jmethodID m = c ? env->GetMethodID(c, name, sig) : nullptr;
    if (c) env->DeleteLocalRef(c);
    if (!m) { env->ExceptionClear(); return nullptr; }
    va_list a; va_start(a, sig);
    jobject r = env->CallObjectMethodV(o, m, a);
    va_end(a);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return nullptr; }
    return r;
}
static jint icall(JNIEnv *env, jobject o, const char *cls, const char *name, const char *sig) {
    jclass c = env->FindClass(cls);
    jmethodID m = c ? env->GetMethodID(c, name, sig) : nullptr;
    if (c) env->DeleteLocalRef(c);
    if (!m) { env->ExceptionClear(); return 0; }
    jint r = env->CallIntMethod(o, m);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return 0; }
    return r;
}
static jobject mk(JNIEnv *env, const char *cls, const char *sig, ...) {
    jclass c = env->FindClass(cls);
    jmethodID m = c ? env->GetMethodID(c, "<init>", sig) : nullptr;
    if (!m) { if (c) env->DeleteLocalRef(c); env->ExceptionClear(); return nullptr; }
    va_list a; va_start(a, sig);
    jobject o = env->NewObjectV(c, m, a);
    va_end(a);
    env->DeleteLocalRef(c);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return nullptr; }
    return o;
}
static void setI(JNIEnv *env, jobject o, const char *cls, const char *f, jint v) {
    jclass c = env->FindClass(cls);
    jfieldID id = c ? env->GetFieldID(c, f, "I") : nullptr;
    if (c) env->DeleteLocalRef(c);
    if (id) env->SetIntField(o, id, v); else env->ExceptionClear();
}
static jint getI(JNIEnv *env, jobject o, const char *cls, const char *f) {
    jclass c = env->FindClass(cls);
    jfieldID id = c ? env->GetFieldID(c, f, "I") : nullptr;
    if (c) env->DeleteLocalRef(c);
    if (!id) { env->ExceptionClear(); return 0; }
    return env->GetIntField(o, id);
}
static int clampi(int v, int lo, int hi) { if (hi < lo) hi = lo; return v < lo ? lo : (v > hi ? hi : v); }
static void vis(JNIEnv *env, jobject v, int on) { vcall(env, v, VW, "setVisibility", "(I)V", on ? 0 : 4); }
static int addv(JNIEnv *env, jobject v, jobject lp) {
    return vcall(env, g_wm, "android/view/ViewManager", "addView",
        "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V", v, lp);
}
static void remv(JNIEnv *env, jobject v) { vcall(env, g_wm, "android/view/ViewManager", "removeView", "(Landroid/view/View;)V", v); }
static void detach(JNIEnv *env) { if (!g_attached) return; remv(env, g_open ? g_panel : g_btn); g_attached = 0; }

static JNIEnv *grabEnv() {
    if (!g_vm) return nullptr;
    JNIEnv *e = nullptr;
    jint r = g_vm->GetEnv((void**)&e, JNI_VERSION_1_6);
    if (r == JNI_EDETACHED) {
        if (g_vm->AttachCurrentThread(&e, nullptr) != JNI_OK) return nullptr;
    }
    return e;
}

static void applyFocus(JNIEnv *env) {
    setI(env, g_plp, LP, "flags", g_tab == 2 ? 32 : 40);
    if (g_attached && g_open)
        vcall(env, g_wm, "android/view/ViewManager", "updateViewLayout",
            "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V", g_panel, g_plp);
}
static void resetPages(JNIEnv *env) {
    for (int i = 0; i < 3; i++) {
        jobject p = g_pages[i];
        if (!p) continue;
        jobject a = ocall(env, p, VW, "animate", "()L" VPA ";");
        if (a) vcall(env, a, VPA, "cancel", "()V");
        vcall(env, p, VW, "setTranslationY", "(F)V", 0.0);
        vcall(env, p, VW, "setAlpha", "(F)V", 1.0);
        vis(env, p, i + 1 == g_tab);
    }
    if (g_hl) {
        jobject a = ocall(env, g_hl, VW, "animate", "()L" VPA ";");
        if (a) vcall(env, a, VPA, "cancel", "()V");
        vcall(env, g_hl, VW, "setTranslationY", "(F)V", (double)((g_tab - 1) * TAB_H));
    }
}
static void panelFinal(JNIEnv *env) {
    jobject a = ocall(env, g_panel, VW, "animate", "()L" VPA ";");
    if (a) vcall(env, a, VPA, "cancel", "()V");
    vcall(env, g_panel, VW, "setScaleX", "(F)V", 1.0);
    vcall(env, g_panel, VW, "setScaleY", "(F)V", 1.0);
    vcall(env, g_panel, VW, "setAlpha", "(F)V", 1.0);
    resetPages(env);
}
static void animTo(JNIEnv *env, jobject v, double sx, double sy, double al, jlong dur, jobject endAct);
static void attach(JNIEnv *env) {
    if (g_open) { panelFinal(env); g_attached = addv(env, g_panel, g_plp); return; }
    int fade = g_fade;
    vcall(env, g_btn, VW, "setAlpha", "(F)V", fade ? 0.0 : 1.0);
    g_attached = addv(env, g_btn, g_blp);
    if (fade) {
        if (g_attached) { g_fade = 0; animTo(env, g_btn, 1.0, 1.0, 1.0, (jlong)BOOT_FADE, nullptr); }
        else vcall(env, g_btn, VW, "setAlpha", "(F)V", 1.0);
    }
}
static void screen(JNIEnv *env, int *w, int *h) {
    *w = 1080; *h = 1920;
    jobject res = ocall(env, g_ctx, CTXC, "getResources", "()Landroid/content/res/Resources;");
    jobject dm = res ? ocall(env, res, "android/content/res/Resources",
        "getDisplayMetrics", "()Landroid/util/DisplayMetrics;") : nullptr;
    if (!dm) return;
    int ww = getI(env, dm, "android/util/DisplayMetrics", "widthPixels");
    int hh = getI(env, dm, "android/util/DisplayMetrics", "heightPixels");
    if (ww > 0 && hh > 0) { *w = ww; *h = hh; }
}
static void animTo(JNIEnv *env, jobject v, double sx, double sy, double al, jlong dur, jobject endAct) {
    jobject a = ocall(env, v, VW, "animate", "()L" VPA ";");
    if (a) a = ocall(env, a, VPA, "scaleX", "(F)L" VPA ";", sx);
    if (a) a = ocall(env, a, VPA, "scaleY", "(F)L" VPA ";", sy);
    if (a) a = ocall(env, a, VPA, "alpha", "(F)L" VPA ";", al);
    if (a) a = ocall(env, a, VPA, "setDuration", "(J)L" VPA ";", dur);
    jobject ip = mk(env, "android/view/animation/DecelerateInterpolator", "()V");
    if (a && ip) a = ocall(env, a, VPA, "setInterpolator", "(Landroid/animation/TimeInterpolator;)L" VPA ";", ip);
    if (a && endAct) ocall(env, a, VPA, "withEndAction", "(Ljava/lang/Runnable;)L" VPA ";", endAct);
}
static void animSlide(JNIEnv *env, jobject v, double ty, double al, jlong dur) {
    jobject a = ocall(env, v, VW, "animate", "()L" VPA ";");
    if (a) a = ocall(env, a, VPA, "translationY", "(F)L" VPA ";", ty);
    if (a) a = ocall(env, a, VPA, "alpha", "(F)L" VPA ";", al);
    if (a) a = ocall(env, a, VPA, "setDuration", "(J)L" VPA ";", dur);
    jobject ip = mk(env, "android/view/animation/DecelerateInterpolator", "()V");
    if (a && ip) ocall(env, a, VPA, "setInterpolator", "(Landroid/animation/TimeInterpolator;)L" VPA ";", ip);
}
static void switchTab(JNIEnv *env, int from, int to) {
    int dir = to > from ? 1 : -1;
    int H = icall(env, g_area, VW, "getHeight", "()I");
    if (H <= 0) H = g_ph;
    for (int i = 0; i < 3; i++)
        if (i + 1 != from && i + 1 != to) vis(env, g_pages[i], 0);
    jobject in = g_pages[to - 1];
    jobject out = g_pages[from - 1];
    vcall(env, in, VW, "setTranslationY", "(F)V", (double)(dir * H));
    vcall(env, in, VW, "setAlpha", "(F)V", 0.0);
    vis(env, in, 1);
    animSlide(env, in, 0.0, 1.0, (jlong)TAB_ANIM);
    animSlide(env, out, (double)(-dir * H), 0.0, (jlong)TAB_ANIM);
    animSlide(env, g_hl, (double)((to - 1) * TAB_H), 1.0, (jlong)TAB_ANIM);
}
static void finishClose(JNIEnv *env) {
    int sw, sh;
    screen(env, &sw, &sh);
    int bx = clampi(getI(env, g_plp, LP, "x") + g_pivx, 0, sw - BS);
    int by = clampi(getI(env, g_plp, LP, "y") + g_pivy, 0, sh - BS);
    setI(env, g_blp, LP, "x", bx);
    setI(env, g_blp, LP, "y", by);
    g_closing = 0;
    detach(env);
    g_open = 0;
}
static void addw(JNIEnv *env, jobject parent, jobject child, int w, int h, double wt) {
    jobject lp = mk(env, "android/widget/LinearLayout$LayoutParams", "(IIF)V", w, h, wt);
    if (lp) vcall(env, parent, VG, "addView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V", child, lp);
}
static void addf(JNIEnv *env, jobject parent, jobject child, int w, int h) {
    jobject lp = mk(env, "android/view/ViewGroup$LayoutParams", "(II)V", w, h);
    if (lp) vcall(env, parent, VG, "addView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V", child, lp);
}
static jobject label(JNIEnv *env, jobject ctx, const char *cls, const char *text, double size) {
    jobject t = mk(env, cls, CTX, ctx);
    if (!t) return nullptr;
    vcall(env, t, TV, "setText", "(Ljava/lang/CharSequence;)V", env->NewStringUTF(text));
    vcall(env, t, TV, "setTextColor", "(I)V", (jint)-1);
    vcall(env, t, TV, "setTextSize", "(F)V", size);
    return t;
}
static jobject clicker(JNIEnv *env, int id) { return mk(env, "com/rokori/client/Click", "(I)V", id); }
static void rounded(JNIEnv *env, jobject v, jint argb, double radius) {
    jobject g = mk(env, GD, "()V");
    if (!g) return;
    vcall(env, g, GD, "setColor", "(I)V", argb);
    vcall(env, g, GD, "setCornerRadius", "(F)V", radius);
    vcall(env, v, VW, "setBackground", "(Landroid/graphics/drawable/Drawable;)V", g);
}
static void mono(JNIEnv *env, jobject tv) {
    jclass tfc = env->FindClass("android/graphics/Typeface");
    jfieldID mf = tfc ? env->GetStaticFieldID(tfc, "MONOSPACE", "Landroid/graphics/Typeface;") : nullptr;
    if (mf) {
        jobject m = env->GetStaticObjectField(tfc, mf);
        if (m) vcall(env, tv, TV, "setTypeface", "(Landroid/graphics/Typeface;)V", m);
    }
    env->ExceptionClear();
    if (tfc) env->DeleteLocalRef(tfc);
}
static void pressFx(JNIEnv *env, jobject view) {
    jclass pc = env->FindClass("android/animation/PropertyValuesHolder");
    jclass oc = env->FindClass("android/animation/ObjectAnimator");
    if (!pc || !oc) { env->ExceptionClear(); return; }
    jmethodID ofF = env->GetStaticMethodID(pc, "ofFloat", "(Ljava/lang/String;[F)Landroid/animation/PropertyValuesHolder;");
    jmethodID ofP = env->GetStaticMethodID(oc, "ofPropertyValuesHolder", "(Ljava/lang/Object;[Landroid/animation/PropertyValuesHolder;)Landroid/animation/ObjectAnimator;");
    if (!ofF || !ofP) { env->ExceptionClear(); return; }
    jobject sla = mk(env, "android/animation/StateListAnimator", "()V");
    if (!sla) return;
    const char *props[2] = { "scaleX", "scaleY" };
    for (int s = 0; s < 2; s++) {
        jfloat to = (s == 0) ? PRESS_SCALE : 1.0f;
        jfloatArray fa = env->NewFloatArray(1);
        if (!fa) return;
        env->SetFloatArrayRegion(fa, 0, 1, &to);
        jobjectArray hs = env->NewObjectArray(2, pc, nullptr);
        if (!hs) return;
        for (int p = 0; p < 2; p++) {
            jobject h = env->CallStaticObjectMethod(pc, ofF, env->NewStringUTF(props[p]), fa);
            if (env->ExceptionCheck() || !h) { env->ExceptionClear(); return; }
            env->SetObjectArrayElement(hs, p, h);
        }
        jobject anim = env->CallStaticObjectMethod(oc, ofP, view, hs);
        if (env->ExceptionCheck() || !anim) { env->ExceptionClear(); return; }
        ocall(env, anim, "android/animation/ObjectAnimator", "setDuration", "(J)Landroid/animation/ObjectAnimator;", (jlong)(s == 0 ? 90 : 140));
        jintArray st = env->NewIntArray(s == 0 ? 1 : 0);
        if (!st) return;
        if (s == 0) { jint pressed = 0x010100a7; env->SetIntArrayRegion(st, 0, 1, &pressed); }
        vcall(env, sla, "android/animation/StateListAnimator", "addState", "([ILandroid/animation/Animator;)V", st, anim);
    }
    vcall(env, view, VW, "setStateListAnimator", "(Landroid/animation/StateListAnimator;)V", sla);
}
static jobject button(JNIEnv *env, jobject ctx, const char *text, jint color, int id) {
    jobject b = label(env, ctx, "android/widget/Button", text, 14.0);
    if (!b) return nullptr;
    vcall(env, b, TV, "setTransformationMethod", "(Landroid/text/method/TransformationMethod;)V", (jobject)nullptr);
    vcall(env, b, TV, "setMinWidth", "(I)V", 0);
    vcall(env, b, TV, "setMinHeight", "(I)V", 0);
    vcall(env, b, TV, "setMaxLines", "(I)V", 1);
    vcall(env, b, TV, "setAutoSizeTextTypeUniformWithConfiguration", "(IIII)V", 9, 14, 1, 2);
    rounded(env, b, color, 18.0);
    vcall(env, b, VW, "setPadding", "(IIII)V", 24, 24, 24, 24);
    jobject cl = clicker(env, id);
    if (cl) vcall(env, b, VW, "setOnClickListener", "(Landroid/view/View$OnClickListener;)V", cl);
    pressFx(env, b);
    return b;
}
static jobject icon(JNIEnv *env, jobject ctx, const unsigned char *data, int len, int size) {
    jsize n = (jsize)len;
    jbyteArray arr = env->NewByteArray(n);
    if (!arr) return nullptr;
    env->SetByteArrayRegion(arr, 0, n, (const jbyte *)data);
    jclass bf = env->FindClass("android/graphics/BitmapFactory");
    jmethodID dm = bf ? env->GetStaticMethodID(bf, "decodeByteArray", "([BII)Landroid/graphics/Bitmap;") : nullptr;
    if (!dm) { env->ExceptionClear(); return nullptr; }
    jobject bmp = env->CallStaticObjectMethod(bf, dm, arr, 0, (jint)n);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return nullptr; }
    if (!bmp) return nullptr;
    jobject res = ocall(env, ctx, CTXC, "getResources", "()Landroid/content/res/Resources;");
    jobject d = res ? mk(env, "android/graphics/drawable/BitmapDrawable",
        "(Landroid/content/res/Resources;Landroid/graphics/Bitmap;)V", res, bmp) : nullptr;
    if (d) vcall(env, d, "android/graphics/drawable/Drawable", "setBounds", "(IIII)V", 0, 0, size, size);
    return d;
}
static void leftIcon(JNIEnv *env, jobject tv, jobject ctx, const unsigned char *png, int len, int size) {
    jobject ic = icon(env, ctx, png, len, size);
    if (!ic) return;
    vcall(env, tv, TV, "setCompoundDrawables",
        "(Landroid/graphics/drawable/Drawable;Landroid/graphics/drawable/Drawable;Landroid/graphics/drawable/Drawable;Landroid/graphics/drawable/Drawable;)V",
        ic, (jobject)nullptr, (jobject)nullptr, (jobject)nullptr);
    vcall(env, tv, TV, "setCompoundDrawablePadding", "(I)V", 16);
}
static void toast(JNIEnv *env, const char *msg) {
    jclass tc = env->FindClass("android/widget/Toast");
    jmethodID mt = tc ? env->GetStaticMethodID(tc, "makeText",
        "(Landroid/content/Context;Ljava/lang/CharSequence;I)Landroid/widget/Toast;") : nullptr;
    if (!mt) { env->ExceptionClear(); return; }
    jobject t = env->CallStaticObjectMethod(tc, mt, g_ctx, env->NewStringUTF(msg), 0);
    if (env->ExceptionCheck() || !t) { env->ExceptionClear(); return; }
    vcall(env, t, "android/widget/Toast", "show", "()V");
    env->DeleteLocalRef(tc);
}
static jobject clipText(JNIEnv *env) {
    jobject cm = ocall(env, g_ctx, CTXC, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;", env->NewStringUTF("clipboard"));
    if (!cm) return nullptr;
    jobject cd = ocall(env, cm, "android/content/ClipboardManager", "getPrimaryClip", "()Landroid/content/ClipData;");
    if (!cd) return nullptr;
    if (icall(env, cd, "android/content/ClipData", "getItemCount", "()I") < 1) return nullptr;
    jobject item = ocall(env, cd, "android/content/ClipData", "getItemAt", "(I)Landroid/content/ClipData$Item;", 0);
    if (!item) return nullptr;
    jobject cs = ocall(env, item, "android/content/ClipData$Item", "coerceToText", "(Landroid/content/Context;)Ljava/lang/CharSequence;", g_ctx);
    if (!cs) return nullptr;
    if (icall(env, cs, "java/lang/CharSequence", "length", "()I") == 0) return nullptr;
    return cs;
}

/* ------------------------------------------------------------------ VM */
static lua_State *g_L = nullptr;
static lua_State *g_T = nullptr;
static size_t g_mem = 0;
static clock_t g_t0;
static unsigned g_tick = 0;
static int g_timedout = 0;
static char g_out[OUT_CAP];
static size_t g_outn = 0;
static int g_trunc = 0;
static int g_genv_ref = LUA_NOREF;

#define MAX_WAIT 256
struct Waiter { lua_State *co; int ref; double wake; double start; int used; };
static Waiter g_wait[MAX_WAIT];
static int g_tickPending = 0;
static jobject g_handler = nullptr;

static double nowSec() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}
static void *l_alloc(void *ud, void *ptr, size_t osize, size_t nsize) {
    (void)ud;
    size_t old = ptr ? osize : 0;
    if (nsize == 0) { if (ptr) { g_mem -= old; free(ptr); } return nullptr; }
    if (g_mem - old + nsize > MEM_LIMIT) return nullptr;
    void *p = realloc(ptr, nsize);
    if (p) g_mem = g_mem - old + nsize;
    return p;
}
static void outAdd(const char *s, size_t n) {
    size_t room = OUT_LIMIT - g_outn;
    if (n > room) { n = room; g_trunc = 1; }
    memcpy(g_out + g_outn, s, n);
    g_outn += n;
}
static void outStr(const char *s) { outAdd(s, strlen(s)); }

static int l_print(lua_State *L) {
    int n = lua_gettop(L);
    for (int i = 1; i <= n; i++) {
        size_t len = 0;
        const char *s = luaL_tolstring(L, i, &len);
        if (i > 1) outStr("\t");
        if (s) outAdd(s, len);
        lua_pop(L, 1);
    }
    outStr("\n");
    return 0;
}
static void l_interrupt(lua_State *L, int gc) {
    if (gc >= 0) return;
    if (!g_timedout) {
        if ((++g_tick & 0xFFF) != 0) return;
        if ((clock() - g_t0) <= (clock_t)(RUN_SECS * CLOCKS_PER_SEC)) return;
        g_timedout = 1;
    }
    lua_rawcheckstack(L, 1);
    luaL_error(L, "script timed out (%d s)", RUN_SECS);
}
static int doWait(lua_State *L, double dflt) {
    double secs = luaL_optnumber(L, 1, dflt);
    if (!(secs > 0.0)) secs = 0.0;
    if (secs > 86400.0) secs = 86400.0;
    if (!lua_isyieldable(L)) luaL_error(L, "cannot wait here");
    int slot = -1;
    for (int i = 0; i < MAX_WAIT; i++) if (!g_wait[i].used) { slot = i; break; }
    if (slot < 0) luaL_error(L, "too many threads are waiting");
    lua_pushthread(L);
    int ref = lua_ref(L, -1);
    lua_pop(L, 1);
    double t = nowSec();
    g_wait[slot].co = L; g_wait[slot].ref = ref; g_wait[slot].start = t; g_wait[slot].wake = t + secs; g_wait[slot].used = 1;
    return lua_yield(L, 0);
}
static int l_taskwait(lua_State *L) { return doWait(L, 0.0); }
static int l_wait(lua_State *L)     { return doWait(L, 0.03); }

/* ------------------------------------------------------------------ UNC helpers */
static int l_identify(lua_State *L)        { lua_pushstring(L, "CorkScrew"); return 1; }
static int l_getexecutorname(lua_State *L) { lua_pushstring(L, "CorkScrew"); return 1; }
static int l_getgenv(lua_State *L) {
    if (g_genv_ref == LUA_NOREF) { lua_newtable(L); return 1; }
    lua_getref(L, g_genv_ref);
    return 1;
}
static int l_getrenv(lua_State *L) { lua_pushglobaltable(L); return 1; }
static int l_getreg(lua_State *L)  { lua_newtable(L); return 1; }
static int l_getgc(lua_State *L)   { lua_newtable(L); return 1; }
static int l_getrawmetatable(lua_State *L) {
    if (!lua_getmetatable(L, 1)) { lua_pushnil(L); return 1; }
    return 1;
}
static int l_setreadonly(lua_State *L) { lua_setreadonly(L, 1, lua_toboolean(L, 2)); return 0; }
static int l_isreadonly(lua_State *L)  { lua_pushboolean(L, lua_getreadonly(L, 1)); return 1; }
static int l_hookfunction(lua_State *L) {
    lua_pushvalue(L, 2);
    if (lua_setupvalue(L, 1, 1) == nullptr) { lua_pushnil(L); return 1; }
    lua_pushvalue(L, 1);
    return 1;
}
static int l_hookmetamethod(lua_State *L) {
    if (!lua_getmetatable(L, 1)) { lua_pushnil(L); return 1; }
    lua_pushvalue(L, 2);
    lua_pushvalue(L, 3);
    lua_rawset(L, -3);
    lua_pop(L, 1);
    lua_pushboolean(L, 1);
    return 1;
}
static int l_getnamecallmethod(lua_State *L) { lua_pushstring(L, ""); return 1; }
static int l_checkcaller(lua_State *L)        { lua_pushboolean(L, 1); return 1; }
static int l_loadstring(lua_State *L) {
    size_t len = 0;
    const char *code = luaL_checklstring(L, 1, &len);
    size_t bsz = 0;
    char *bc = luau_compile(code, len, nullptr, &bsz);
    if (!bc) { lua_pushnil(L); lua_pushstring(L, "compile failed"); return 2; }
    int rc = luau_load(L, "=loadstring", bc, bsz, 0);
    free(bc);
    if (rc != 0) { lua_pushnil(L); lua_insert(L, -2); return 2; }
    return 1;
}
static int l_HttpGet(lua_State *L) {
    JNIEnv *env = grabEnv();
    if (!env) { lua_pushnil(L); return 1; }
    const char *url = luaL_checkstring(L, 1);
    jobject u = mk(env, "java/net/URL", "(Ljava/lang/String;)V", env->NewStringUTF(url));
    if (!u) { lua_pushnil(L); return 1; }
    jobject stream = ocall(env, u, "java/net/URL", "openStream", "()Ljava/io/InputStream;");
    if (!stream) { lua_pushnil(L); return 1; }
    jobject baos = mk(env, "java/io/ByteArrayOutputStream", "()V");
    jbyteArray buf = env->NewByteArray(4096);
    jclass isc = env->FindClass("java/io/InputStream");
    jmethodID readM = isc ? env->GetMethodID(isc, "read", "([B)I") : nullptr;
    if (isc) env->DeleteLocalRef(isc);
    if (!readM || !baos) { lua_pushnil(L); return 1; }
    int n;
    while ((n = env->CallIntMethod(stream, readM, buf)) > 0) {
        vcall(env, baos, "java/io/ByteArrayOutputStream", "write", "([BII)V", buf, 0, n);
    }
    env->ExceptionClear();
    jclass bc = env->FindClass("java/io/ByteArrayOutputStream");
    jmethodID toArr = bc ? env->GetMethodID(bc, "toByteArray", "()[B") : nullptr;
    if (bc) env->DeleteLocalRef(bc);
    if (!toArr) { lua_pushnil(L); return 1; }
    jbyteArray result = (jbyteArray)env->CallObjectMethod(baos, toArr);
    if (!result) { lua_pushnil(L); return 1; }
    jsize rlen = env->GetArrayLength(result);
    jbyte *rbytes = env->GetByteArrayElements(result, nullptr);
    lua_pushlstring(L, (const char*)rbytes, (size_t)rlen);
    env->ReleaseByteArrayElements(result, rbytes, JNI_ABORT);
    return 1;
}
static int l_request(lua_State *L) {
    lua_newtable(L);
    lua_pushboolean(L, 0); lua_setfield(L, -2, "Success");
    lua_pushinteger(L, 0); lua_setfield(L, -2, "StatusCode");
    lua_pushstring(L, ""); lua_setfield(L, -2, "Body");
    return 1;
}
static int l_getthreadidentity(lua_State *L) { lua_pushinteger(L, 7); return 1; }
static int l_setthreadidentity(lua_State *L) { (void)L; return 0; }
static int l_getinstances(lua_State *L)   { lua_newtable(L); return 1; }
static int l_getnilinstances(lua_State *L){ lua_newtable(L); return 1; }
static int l_firetouchinterest(lua_State *L){ return 0; }
static int l_getconnections(lua_State *L) { lua_newtable(L); return 1; }
static int l_getscripts(lua_State *L)     { lua_newtable(L); return 1; }
static int l_getloadedmodules(lua_State *L){ lua_newtable(L); return 1; }
static int l_getsenv(lua_State *L)        { lua_newtable(L); return 1; }
static int l_getscriptclosure(lua_State *L){ lua_pushnil(L); return 1; }
static int l_writefile(lua_State *L) {
    JNIEnv *env = grabEnv();
    if (!env) { lua_pushboolean(L, 0); return 1; }
    const char *path = luaL_checkstring(L, 1);
    size_t len = 0;
    const char *data = luaL_checklstring(L, 2, &len);
    jobject fos = mk(env, "java/io/FileOutputStream", "(Ljava/lang/String;)V", env->NewStringUTF(path));
    if (!fos) { lua_pushboolean(L, 0); return 1; }
    jbyteArray bytes = env->NewByteArray((jsize)len);
    env->SetByteArrayRegion(bytes, 0, (jsize)len, (const jbyte*)data);
    vcall(env, fos, "java/io/FileOutputStream", "write", "([B)V", bytes);
    vcall(env, fos, "java/io/FileOutputStream", "close", "()V");
    lua_pushboolean(L, 1);
    return 1;
}
static int l_readfile(lua_State *L) {
    JNIEnv *env = grabEnv();
    if (!env) { lua_pushnil(L); return 1; }
    const char *path = luaL_checkstring(L, 1);
    jobject fis = mk(env, "java/io/FileInputStream", "(Ljava/lang/String;)V", env->NewStringUTF(path));
    if (!fis) { lua_pushnil(L); return 1; }
    jobject baos = mk(env, "java/io/ByteArrayOutputStream", "()V");
    jbyteArray buf = env->NewByteArray(4096);
    jclass isc = env->FindClass("java/io/InputStream");
    jmethodID readM = isc ? env->GetMethodID(isc, "read", "([B)I") : nullptr;
    if (isc) env->DeleteLocalRef(isc);
    if (!readM || !baos) { lua_pushnil(L); return 1; }
    int n;
    while ((n = env->CallIntMethod(fis, readM, buf)) > 0) {
        vcall(env, baos, "java/io/ByteArrayOutputStream", "write", "([BII)V", buf, 0, n);
    }
    env->ExceptionClear();
    jclass bc = env->FindClass("java/io/ByteArrayOutputStream");
    jmethodID toArr = bc ? env->GetMethodID(bc, "toByteArray", "()[B") : nullptr;
    if (bc) env->DeleteLocalRef(bc);
    if (!toArr) { lua_pushnil(L); return 1; }
    jbyteArray result = (jbyteArray)env->CallObjectMethod(baos, toArr);
    if (!result) { lua_pushnil(L); return 1; }
    jsize rlen = env->GetArrayLength(result);
    jbyte *rbytes = env->GetByteArrayElements(result, nullptr);
    lua_pushlstring(L, (const char*)rbytes, (size_t)rlen);
    env->ReleaseByteArrayElements(result, rbytes, JNI_ABORT);
    return 1;
}
static int l_isfile(lua_State *L) {
    JNIEnv *env = grabEnv();
    if (!env) { lua_pushboolean(L, 0); return 1; }
    const char *path = luaL_checkstring(L, 1);
    jobject f = mk(env, "java/io/File", "(Ljava/lang/String;)V", env->NewStringUTF(path));
    lua_pushboolean(L, f && icall(env, f, "java/io/File", "isFile", "()Z"));
    return 1;
}
static int l_isfolder(lua_State *L) {
    JNIEnv *env = grabEnv();
    if (!env) { lua_pushboolean(L, 0); return 1; }
    const char *path = luaL_checkstring(L, 1);
    jobject f = mk(env, "java/io/File", "(Ljava/lang/String;)V", env->NewStringUTF(path));
    lua_pushboolean(L, f && icall(env, f, "java/io/File", "isDirectory", "()Z"));
    return 1;
}
static int l_makefolder(lua_State *L) {
    JNIEnv *env = grabEnv();
    if (!env) { lua_pushboolean(L, 0); return 1; }
    const char *path = luaL_checkstring(L, 1);
    jobject f = mk(env, "java/io/File", "(Ljava/lang/String;)V", env->NewStringUTF(path));
    lua_pushboolean(L, f && icall(env, f, "java/io/File", "mkdirs", "()Z"));
    return 1;
}
static int l_delfile(lua_State *L) {
    JNIEnv *env = grabEnv();
    if (!env) { lua_pushboolean(L, 0); return 1; }
    const char *path = luaL_checkstring(L, 1);
    jobject f = mk(env, "java/io/File", "(Ljava/lang/String;)V", env->NewStringUTF(path));
    lua_pushboolean(L, f && icall(env, f, "java/io/File", "delete", "()Z"));
    return 1;
}
static int l_delfolder(lua_State *L) { return l_delfile(L); }
static int l_listfiles(lua_State *L) {
    JNIEnv *env = grabEnv();
    lua_newtable(L);
    if (!env) return 1;
    const char *path = luaL_checkstring(L, 1);
    jobject f = mk(env, "java/io/File", "(Ljava/lang/String;)V", env->NewStringUTF(path));
    if (!f) return 1;
    jobject arr = ocall(env, f, "java/io/File", "listFiles", "()[Ljava/io/File;");
    if (!arr) return 1;
    jobjectArray ja = (jobjectArray)arr;
    jsize n = env->GetArrayLength(ja);
    int idx = 1;
    for (jsize i = 0; i < n; i++) {
        jobject fi = env->GetObjectArrayElement(ja, i);
        if (!fi) continue;
        jobject name = ocall(env, fi, "java/io/File", "getName", "()Ljava/lang/String;");
        if (name) {
            const char *cs = env->GetStringUTFChars((jstring)name, nullptr);
            lua_pushstring(L, cs);
            lua_rawseti(L, -2, idx++);
            env->ReleaseStringUTFChars((jstring)name, cs);
        }
    }
    return 1;
}
static int l_appendfile(lua_State *L) {
    JNIEnv *env = grabEnv();
    if (!env) { lua_pushboolean(L, 0); return 1; }
    const char *path = luaL_checkstring(L, 1);
    size_t len = 0;
    const char *data = luaL_checklstring(L, 2, &len);
    jobject fos = mk(env, "java/io/FileOutputStream", "(Ljava/lang/String;Z)V", env->NewStringUTF(path), 1);
    if (!fos) { lua_pushboolean(L, 0); return 1; }
    jbyteArray bytes = env->NewByteArray((jsize)len);
    env->SetByteArrayRegion(bytes, 0, (jsize)len, (const jbyte*)data);
    vcall(env, fos, "java/io/FileOutputStream", "write", "([B)V", bytes);
    vcall(env, fos, "java/io/FileOutputStream", "close", "()V");
    lua_pushboolean(L, 1);
    return 1;
}
static int l_setclipboard(lua_State *L) {
    JNIEnv *env = grabEnv();
    if (!env) return 0;
    const char *text = luaL_checkstring(L, 1);
    jobject cm = ocall(env, g_ctx, CTXC, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;", env->NewStringUTF("clipboard"));
    if (cm) {
        jclass cc = env->FindClass("android/content/ClipData");
        jmethodID np = cc ? env->GetStaticMethodID(cc, "newPlainText", "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;") : nullptr;
        if (np) {
            jobject clip = env->CallStaticObjectMethod(cc, np, env->NewStringUTF("CorkScrew"), env->NewStringUTF(text));
            vcall(env, cm, "android/content/ClipboardManager", "setPrimaryClip", "(Landroid/content/ClipData;)V", clip);
        }
    }
    return 0;
}
static int l_getclipboard(lua_State *L) {
    JNIEnv *env = grabEnv();
    if (!env) { lua_pushstring(L, ""); return 1; }
    jobject cs = clipText(env);
    if (!cs) { lua_pushstring(L, ""); return 1; }
    jstring js = (jstring)ocall(env, cs, "java/lang/Object", "toString", "()Ljava/lang/String;");
    const char *c = js ? env->GetStringUTFChars(js, nullptr) : nullptr;
    lua_pushstring(L, c ? c : "");
    if (c) env->ReleaseStringUTFChars(js, c);
    return 1;
}
static int l_isourclosure(lua_State *L)        { lua_pushboolean(L, 0); return 1; }
static int l_isexecutorclosure(lua_State *L)   { lua_pushboolean(L, 1); return 1; }
static int l_getmenv(lua_State *L)             { lua_newtable(L); return 1; }
static int l_getupvalue(lua_State *L) {
    const char *name = lua_getupvalue(L, 1, (int)luaL_checkinteger(L, 2));
    if (!name) { lua_pushnil(L); return 1; }
    lua_pushstring(L, name);
    lua_pushvalue(L, -2);
    return 2;
}
static int l_setupvalue(lua_State *L) {
    const char *name = lua_setupvalue(L, 1, (int)luaL_checkinteger(L, 2));
    lua_pushstring(L, name ? name : "");
    return 1;
}
static int l_getupvalues(lua_State *L) {
    lua_newtable(L);
    int i = 1;
    const char *name;
    while ((name = lua_getupvalue(L, 1, i)) != nullptr) {
        lua_pushstring(L, name);
        lua_pushvalue(L, -2);
        lua_settable(L, -5);
        lua_pop(L, 1);
        i++;
    }
    return 1;
}
static int l_getconstant(lua_State *L)  { lua_pushnil(L); return 1; }
static int l_setconstant(lua_State *L)  { return 0; }
static int l_getconstants(lua_State *L) { lua_newtable(L); return 1; }
static int l_getproto(lua_State *L)     { lua_pushnil(L); return 1; }
static int l_getprotos(lua_State *L)    { lua_newtable(L); return 1; }
static int l_getstack(lua_State *L)     { lua_newtable(L); return 1; }
static int l_setstack(lua_State *L)     { return 0; }
static int l_getinfo(lua_State *L) {
    lua_newtable(L);
    lua_pushstring(L, "C"); lua_setfield(L, -2, "source");
    lua_pushstring(L, "CorkScrew"); lua_setfield(L, -2, "name");
    return 1;
}
static int l_getfenv(lua_State *L) { lua_pushglobaltable(L); return 1; }
static int l_setfenv(lua_State *L) { return 0; }

static void reg(lua_State *L, const char *name, lua_CFunction fn) {
    lua_pushcfunction(L, fn, name);
    lua_setglobal(L, name);
}

static int initVM() {
    g_L = lua_newstate(l_alloc, nullptr);
    if (!g_L) return 0;
    luaL_openlibs(g_L);

    reg(g_L, "print", l_print);
    reg(g_L, "wait", l_wait);
    reg(g_L, "task.wait", l_taskwait);
    reg(g_L, "identifyexecutor", l_identify);
    reg(g_L, "getexecutorname", l_getexecutorname);

    reg(g_L, "getgenv", l_getgenv);
    reg(g_L, "getrenv", l_getrenv);
    reg(g_L, "getreg", l_getreg);
    reg(g_L, "getgc", l_getgc);
    reg(g_L, "getrawmetatable", l_getrawmetatable);
    reg(g_L, "setreadonly", l_setreadonly);
    reg(g_L, "isreadonly", l_isreadonly);

    reg(g_L, "hookfunction", l_hookfunction);
    reg(g_L, "hookmetamethod", l_hookmetamethod);
    reg(g_L, "getnamecallmethod", l_getnamecallmethod);
    reg(g_L, "checkcaller", l_checkcaller);

    reg(g_L, "loadstring", l_loadstring);

    reg(g_L, "HttpGet", l_HttpGet);
    reg(g_L, "request", l_request);
    reg(g_L, "http_request", l_request);

    reg(g_L, "getthreadidentity", l_getthreadidentity);
    reg(g_L, "setthreadidentity", l_setthreadidentity);

    reg(g_L, "getinstances", l_getinstances);
    reg(g_L, "getnilinstances", l_getnilinstances);
    reg(g_L, "firetouchinterest", l_firetouchinterest);
    reg(g_L, "getconnections", l_getconnections);
    reg(g_L, "getscripts", l_getscripts);
    reg(g_L, "getloadedmodules", l_getloadedmodules);
    reg(g_L, "getsenv", l_getsenv);
    reg(g_L, "getscriptclosure", l_getscriptclosure);

    reg(g_L, "writefile", l_writefile);
    reg(g_L, "readfile", l_readfile);
    reg(g_L, "isfile", l_isfile);
    reg(g_L, "isfolder", l_isfolder);
    reg(g_L, "makefolder", l_makefolder);
    reg(g_L, "delfile", l_delfile);
    reg(g_L, "delfolder", l_delfolder);
    reg(g_L, "listfiles", l_listfiles);
    reg(g_L, "appendfile", l_appendfile);

    reg(g_L, "setclipboard", l_setclipboard);
    reg(g_L, "getclipboard", l_getclipboard);

    reg(g_L, "isourclosure", l_isourclosure);
    reg(g_L, "isexecutorclosure", l_isexecutorclosure);
    reg(g_L, "getmenv", l_getmenv);

    reg(g_L, "getupvalue", l_getupvalue);
    reg(g_L, "setupvalue", l_setupvalue);
    reg(g_L, "getupvalues", l_getupvalues);
    reg(g_L, "getconstant", l_getconstant);
    reg(g_L, "setconstant", l_setconstant);
    reg(g_L, "getconstants", l_getconstants);
    reg(g_L, "getproto", l_getproto);
    reg(g_L, "getprotos", l_getprotos);
    reg(g_L, "getstack", l_getstack);
    reg(g_L, "setstack", l_setstack);
    reg(g_L, "getinfo", l_getinfo);
    reg(g_L, "getfenv", l_getfenv);
    reg(g_L, "setfenv", l_setfenv);

    /* genv: writable table with __index = real globals */
    lua_newtable(g_L);
    lua_newtable(g_L);
    lua_pushglobaltable(g_L);
    lua_setfield(g_L, -2, "__index");
    lua_setmetatable(g_L, -2);
    g_genv_ref = lua_ref(g_L, -1);
    lua_pop(g_L, 1);

    /* task table */
    lua_newtable(g_L);
    lua_pushcfunction(g_L, l_taskwait, "wait");  lua_setfield(g_L, -2, "wait");
    lua_pushcfunction(g_L, l_taskwait, "delay"); lua_setfield(g_L, -2, "delay");
    lua_setglobal(g_L, "task");

    lua_callbacks(g_L)->interrupt = l_interrupt;
    g_T = lua_newthread(g_L);
    lua_ref(g_L, -1);
    lua_pop(g_L, 1);
    return 1;
}

static void resumeThread(lua_State *co, int nargs) {
    g_t0 = clock();
    g_tick = 0;
    g_timedout = 0;
    int st = lua_resume(co, nullptr, nargs);
    if (st != LUA_OK && st != LUA_YIELD) {
        size_t n = 0;
        const char *m = lua_tolstring(co, -1, &n);
        outStr("error: ");
        if (m) outAdd(m, n); else outStr("(error object is not a string)");
        outStr("\n");
    }
    g_timedout = 0;
}
static void runLua(const char *code, size_t len, const char *chunk) {
    if (!g_L && !initVM()) { g_L = nullptr; outStr("error: could not start the Luau VM\n"); return; }
    size_t bsz = 0;
    char *bc = luau_compile(code, len, nullptr, &bsz);
    if (!bc) { outStr("error: out of memory while compiling\n"); return; }
    lua_State *co = lua_newthread(g_T);
    int ref = lua_ref(g_T, -1);
    lua_pop(g_T, 1);
    int rc = luau_load(co, chunk, bc, bsz, 0);
    free(bc);
    if (rc != 0) {
        size_t n = 0;
        const char *m = lua_tolstring(co, -1, &n);
        outStr("error: ");
        if (m) outAdd(m, n); else outStr("(error object is not a string)");
        outStr("\n");
    } else {
        resumeThread(co, 0);
    }
    lua_unref(g_T, ref);
}
static jstring jstr(JNIEnv *env, const char *s, size_t n) {
    jchar *buf = (jchar *)malloc((n + 1) * sizeof(jchar));
    if (!buf) return nullptr;
    size_t o = 0, i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        unsigned cp;
        int len;
        if (c < 0x80)               { cp = c;        len = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        else { buf[o++] = 0xFFFD; i++; continue; }
        if (i + len > n) { buf[o++] = 0xFFFD; break; }
        int ok = 1;
        for (int k = 1; k < len; k++) {
            unsigned char cc = (unsigned char)s[i + k];
            if ((cc & 0xC0) != 0x80) { ok = 0; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (!ok) { buf[o++] = 0xFFFD; i++; continue; }
        i += len;
        if (cp >= 0x10000) {
            if (cp > 0x10FFFF) { buf[o++] = 0xFFFD; continue; }
            cp -= 0x10000;
            buf[o++] = (jchar)(0xD800 + (cp >> 10));
            buf[o++] = (jchar)(0xDC00 + (cp & 0x3FF));
        } else {
            buf[o++] = (jchar)cp;
        }
    }
    jstring r = env->NewString(buf, (jsize)o);
    free(buf);
    return r;
}
static void scrollEnd(JNIEnv *env, jobject tv) {
    jobject lay = ocall(env, tv, TV, "getLayout", "()Landroid/text/Layout;");
    if (!lay) return;
    int lines = icall(env, tv, TV, "getLineCount", "()I");
    jclass lc = env->FindClass("android/text/Layout");
    jmethodID lt = lc ? env->GetMethodID(lc, "getLineTop", "(I)I") : nullptr;
    if (lc) env->DeleteLocalRef(lc);
    if (!lt) { env->ExceptionClear(); return; }
    int top = env->CallIntMethod(lay, lt, lines);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return; }
    int pad = icall(env, tv, TV, "getTotalPaddingTop", "()I") + icall(env, tv, TV, "getTotalPaddingBottom", "()I");
    int h = icall(env, tv, VW, "getHeight", "()I");
    int amt = top + pad - h;
    vcall(env, tv, VW, "scrollTo", "(II)V", 0, amt > 0 ? amt : 0);
}
static void conFlush(JNIEnv *env) {
    if (!g_con || (g_outn == 0 && !g_trunc)) return;
    if (g_trunc) {
        const char *t = "\n[output truncated]\n";
        size_t tl = strlen(t);
        memcpy(g_out + g_outn, t, tl);
        g_outn += tl;
    }
    env->PushLocalFrame(32);
    jstring js = jstr(env, g_out, g_outn);
    if (js) vcall(env, g_con, TV, "append", "(Ljava/lang/CharSequence;)V", js);
    int len = icall(env, g_con, TV, "length", "()I");
    if (len > CON_MAX) {
        jobject ed = ocall(env, g_con, TV, "getEditableText", "()Landroid/text/Editable;");
        if (ed) ocall(env, ed, "android/text/Editable", "delete", "(II)Landroid/text/Editable;", 0, len - CON_KEEP);
    }
    scrollEnd(env, g_con);
    env->PopLocalFrame(nullptr);
    g_outn = 0;
    g_trunc = 0;
}
static void scheduleIfNeeded(JNIEnv *env) {
    if (g_tickPending) return;
    int any = 0;
    for (int i = 0; i < MAX_WAIT; i++) if (g_wait[i].used) { any = 1; break; }
    if (!any) return;
    if (!g_handler) {
        jclass lc = env->FindClass("android/os/Looper");
        jmethodID gm = lc ? env->GetStaticMethodID(lc, "getMainLooper", "()Landroid/os/Looper;") : nullptr;
        jobject looper = gm ? env->CallStaticObjectMethod(lc, gm) : nullptr;
        if (lc) env->DeleteLocalRef(lc);
        if (!looper) { env->ExceptionClear(); return; }
        jobject h = mk(env, "android/os/Handler", "(Landroid/os/Looper;)V", looper);
        if (!h) return;
        g_handler = env->NewGlobalRef(h);
    }
    jobject tick = mk(env, "com/rokori/client/Tick", "()V");
    if (!tick) { outStr("error: the Tick class is missing\n"); conFlush(env); return; }
    jclass hc = env->FindClass("android/os/Handler");
    jmethodID pd = hc ? env->GetMethodID(hc, "postDelayed", "(Ljava/lang/Runnable;J)Z") : nullptr;
    if (hc) env->DeleteLocalRef(hc);
    if (!pd) { env->ExceptionClear(); return; }
    env->CallBooleanMethod(g_handler, pd, tick, (jlong)16);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return; }
    g_tickPending = 1;
}
static void schedTick(JNIEnv *env) {
    g_tickPending = 0;
    double t = nowSec();
    Waiter due[MAX_WAIT];
    int nd = 0;
    for (int i = 0; i < MAX_WAIT; i++)
        if (g_wait[i].used && g_wait[i].wake <= t) { due[nd++] = g_wait[i]; g_wait[i].used = 0; }
    for (int i = 0; i < nd; i++) {
        lua_pushnumber(due[i].co, t - due[i].start);
        resumeThread(due[i].co, 1);
        lua_unref(g_L, due[i].ref);
    }
    conFlush(env);
    scheduleIfNeeded(env);
}
static void stopAll(JNIEnv *env) {
    int n = 0;
    for (int i = 0; i < MAX_WAIT; i++)
        if (g_wait[i].used) { lua_unref(g_L, g_wait[i].ref); g_wait[i].used = 0; n++; }
    if (n == 0) outStr("[nothing is waiting]\n");
    else { char msg[64]; snprintf(msg, sizeof(msg), "[stopped %d waiting script%s]\n", n, n == 1 ? "" : "s"); outStr(msg); }
    conFlush(env);
}
static void runString(JNIEnv *env, jstring js, const char *chunk) {
    if (js) {
        const char *code = env->GetStringUTFChars(js, nullptr);
        jsize clen = env->GetStringUTFLength(js);
        if (code) {
            if (clen == 0) outStr("(nothing to run)\n");
            else runLua(code, (size_t)clen, chunk);
            env->ReleaseStringUTFChars(js, code);
        }
    }
    conFlush(env);
    scheduleIfNeeded(env);
    if (g_tab != 3) { int old = g_tab; g_tab = 3; switchTab(env, old, 3); applyFocus(env); }
}
static char g_gbuf[GUT_MAX * 6 + 16];
static void updateGutter(JNIEnv *env) {
    if (!g_edit || !g_gut) return;
    jobject cs = ocall(env, g_edit, TV, "getText", "()Ljava/lang/CharSequence;");
    if (!cs) return;
    jstring js = (jstring)ocall(env, cs, "java/lang/Object", "toString", "()Ljava/lang/String;");
    if (!js) return;
    jsize n = env->GetStringLength(js);
    const jchar *c = env->GetStringChars(js, nullptr);
    int lines = 1;
    if (c) { for (jsize i = 0; i < n; i++) if (c[i] == '\n') lines++; env->ReleaseStringChars(js, c); }
    if (lines == g_lines) return;
    g_lines = lines;
    int shown = lines > GUT_MAX ? GUT_MAX : lines;
    size_t o = 0;
    for (int i = 1; i <= shown; i++)
        o += (size_t)snprintf(g_gbuf + o, sizeof(g_gbuf) - o, i < shown ? "%d\n" : "%d", i);
    jstring gs = jstr(env, g_gbuf, o);
    if (gs) vcall(env, g_gut, TV, "setText", "(Ljava/lang/CharSequence;)V", gs);
}
static void pasteClip(JNIEnv *env) {
    jobject cs = clipText(env);
    if (!cs) { toast(env, "Clipboard is empty or unavailable"); return; }
    jobject ed = ocall(env, g_edit, TV, "getEditableText", "()Landroid/text/Editable;");
    if (!ed) return;
    int len = icall(env, ed, "java/lang/CharSequence", "length", "()I");
    int s = icall(env, g_edit, TV, "getSelectionStart", "()I");
    int e = icall(env, g_edit, TV, "getSelectionEnd", "()I");
    if (s < 0) s = len;
    if (e < 0) e = len;
    int a = s < e ? s : e;
    int b = s < e ? e : s;
    ocall(env, ed, "android/text/Editable", "replace", "(IILjava/lang/CharSequence;)Landroid/text/Editable;", a, b, cs);
    int n = icall(env, cs, "java/lang/CharSequence", "length", "()I");
    vcall(env, g_edit, "android/widget/EditText", "setSelection", "(I)V", a + n);
}
static void copyConsole(JNIEnv *env) {
    jobject cs = ocall(env, g_con, TV, "getText", "()Ljava/lang/CharSequence;");
    if (!cs || icall(env, cs, "java/lang/CharSequence", "length", "()I") == 0) { toast(env, "Console is empty"); return; }
    jobject cm = ocall(env, g_ctx, CTXC, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;", env->NewStringUTF("clipboard"));
    if (!cm) return;
    jclass cc = env->FindClass("android/content/ClipData");
    jmethodID np = cc ? env->GetStaticMethodID(cc, "newPlainText", "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;") : nullptr;
    if (!np) { env->ExceptionClear(); return; }
    jobject clip = env->CallStaticObjectMethod(cc, np, env->NewStringUTF("CorkScrew console"), cs);
    env->DeleteLocalRef(cc);
    if (env->ExceptionCheck() || !clip) { env->ExceptionClear(); return; }
    if (vcall(env, cm, "android/content/ClipboardManager", "setPrimaryClip", "(Landroid/content/ClipData;)V", clip)) toast(env, "Console copied");
}
static void runClip(JNIEnv *env) {
    jobject cs = clipText(env);
    if (!cs) { toast(env, "Clipboard is empty or unavailable"); return; }
    jstring js = (jstring)ocall(env, cs, "java/lang/Object", "toString", "()Ljava/lang/String;");
    runString(env, js, "=clipboard");
}

/* ------------------------------------------------------------------ UI */
static jobject glowBg(JNIEnv *env) {
    jclass dc = env->FindClass("android/graphics/drawable/Drawable");
    if (!dc) { env->ExceptionClear(); return nullptr; }
    jobjectArray arr = env->NewObjectArray(GLOW_K, dc, nullptr);
    if (!arr) { env->ExceptionClear(); return nullptr; }
    for (int k = 0; k < GLOW_K; k++) {
        jobject g = mk(env, GD, "()V");
        if (!g) return nullptr;
        vcall(env, g, GD, "setColor", "(I)V", (jint)((GLOW_ALPHA << 24) | ACCENT));
        vcall(env, g, GD, "setCornerRadius", "(F)V", (double)(28 + (GLOW_K - k) * GLOW_STEP));
        env->SetObjectArrayElement(arr, k, g);
    }
    jobject ld = mk(env, "android/graphics/drawable/LayerDrawable", "([Landroid/graphics/drawable/Drawable;)V", arr);
    if (!ld) return nullptr;
    for (int k = 0; k < GLOW_K; k++)
        vcall(env, ld, "android/graphics/drawable/LayerDrawable", "setLayerInset", "(IIIII)V",
            k, k * GLOW_STEP, k * GLOW_STEP, k * GLOW_STEP, k * GLOW_STEP);
    return ld;
}
static int build(JNIEnv *env, jobject ctx0) {
    jobject ctx = ocall(env, ctx0, CTXC, "getApplicationContext", "()Landroid/content/Context;");
    if (!ctx) ctx = ctx0;
    jobject wm = ocall(env, ctx, CTXC, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;", env->NewStringUTF("window"));
    if (!wm) return 0;

    jobject btn = nullptr;
    jobject bic = icon(env, ctx, CORKSCREW_PNG, (int)sizeof(CORKSCREW_PNG), BS);
    if (bic) {
        btn = mk(env, "android/widget/ImageView", CTX, ctx);
        if (btn) {
            vcall(env, btn, "android/widget/ImageView", "setImageDrawable", "(Landroid/graphics/drawable/Drawable;)V", bic);
            vcall(env, btn, VW, "setPadding", "(IIII)V", BTN_PAD, BTN_PAD, BTN_PAD, BTN_PAD);
        }
    }
    if (!btn) {
        btn = label(env, ctx, TV, "C", 18.0);
        if (!btn) return 0;
        vcall(env, btn, TV, "setGravity", "(I)V", 17);
        vcall(env, btn, TV, "setTypeface", "(Landroid/graphics/Typeface;I)V", (jobject)nullptr, 1);
    }
    jobject gd = mk(env, GD, "()V");
    if (gd) {
        vcall(env, gd, GD, "setShape", "(I)V", 1);
        vcall(env, gd, GD, "setColor", "(I)V", (jint)(0xFF000000u | ACCENT));
        vcall(env, btn, VW, "setBackground", "(Landroid/graphics/drawable/Drawable;)V", gd);
    }
    jobject blp = mk(env, LP, "(IIIII)V", BS, BS, 2038, 8, -3);
    if (!blp) return 0;
    setI(env, blp, LP, "gravity", 51);
    setI(env, blp, LP, "x", 100);
    setI(env, blp, LP, "y", 300);
    jobject drag = mk(env, "com/rokori/client/Drag", DRAGSIG, wm, blp, btn);
    if (drag) vcall(env, btn, VW, "setOnTouchListener", "(Landroid/view/View$OnTouchListener;)V", drag);

    jobject root = mk(env, LL, CTX, ctx);
    if (!root) return 0;
    vcall(env, root, LL, "setOrientation", "(I)V", 1);
    jobject glow = glowBg(env);
    if (glow) vcall(env, root, VW, "setBackground", "(Landroid/graphics/drawable/Drawable;)V", glow);
    vcall(env, root, VW, "setPadding", "(IIII)V", GLOW_K * GLOW_STEP, GLOW_K * GLOW_STEP, GLOW_K * GLOW_STEP, GLOW_K * GLOW_STEP);

    jobject inner = mk(env, LL, CTX, ctx);
    if (!inner) return 0;
    vcall(env, inner, LL, "setOrientation", "(I)V", 1);
    rounded(env, inner, (jint)0xFF202020u, 28.0);
    vcall(env, inner, VW, "setClipToOutline", "(Z)V", 1);
    addw(env, root, inner, -1, 0, 1.0);

    jobject head = mk(env, LL, CTX, ctx);
    if (!head) return 0;
    vcall(env, head, LL, "setOrientation", "(I)V", 0);
    vcall(env, head, VW, "setPadding", "(IIII)V", 36, 14, 18, 6);
    jobject title = label(env, ctx, TV, "CorkScrew", 18.0);
    if (title) {
        vcall(env, title, TV, "setGravity", "(I)V", 16);
        vcall(env, title, TV, "setTypeface", "(Landroid/graphics/Typeface;I)V", (jobject)nullptr, 1);
        leftIcon(env, title, ctx, CORKSCREW_PNG, (int)sizeof(CORKSCREW_PNG), TITLE_ICON);
        addw(env, head, title, 0, -2, 1.0);
    }
    jobject x = label(env, ctx, TV, "X", 18.0);
    if (x) {
        vcall(env, x, TV, "setGravity", "(I)V", 17);
        vcall(env, x, VW, "setPadding", "(IIII)V", 40, 14, 40, 14);
        rounded(env, x, (jint)0xFF343434u, 22.0);
        jobject cl = clicker(env, 0);
        if (cl) vcall(env, x, VW, "setOnClickListener", "(Landroid/view/View$OnClickListener;)V", cl);
        pressFx(env, x);
        addw(env, head, x, -2, -2, 0.0);
    }
    addw(env, inner, head, -1, -2, 0.0);

    jobject body = mk(env, LL, CTX, ctx);
    if (!body) return 0;
    vcall(env, body, LL, "setOrientation", "(I)V", 0);

    jobject sideF = mk(env, FL, CTX, ctx);
    if (!sideF) return 0;
    vcall(env, sideF, VW, "setBackgroundColor", "(I)V", (jint)0xFF2B2B2Bu);
    vcall(env, sideF, VW, "setPadding", "(IIII)V", 12, 12, 12, 12);

    jobject hl = mk(env, VW, CTX, ctx);
    if (!hl) return 0;
    rounded(env, hl, (jint)0xFF111111u, 22.0);
    addf(env, sideF, hl, -1, TAB_H);

    jobject side = mk(env, LL, CTX, ctx);
    if (!side) return 0;
    vcall(env, side, LL, "setOrientation", "(I)V", 1);
    const char *tabs[3] = { "Home", "Editor", "Console" };
    for (int i = 0; i < 3; i++) {
        jobject b = label(env, ctx, "android/widget/Button", tabs[i], 14.0);
        if (!b) continue;
        vcall(env, b, TV, "setTransformationMethod", "(Landroid/text/method/TransformationMethod;)V", (jobject)nullptr);
        vcall(env, b, VW, "setBackgroundColor", "(I)V", (jint)0);
        if (i == 0) leftIcon(env, b, ctx, HOME_PNG, (int)sizeof(HOME_PNG), TAB_ICON);
        if (i == 1) leftIcon(env, b, ctx, NOTEPAD_PNG, (int)sizeof(NOTEPAD_PNG), TAB_ICON);
        if (i == 2) leftIcon(env, b, ctx, CONSOLE_PNG, (int)sizeof(CONSOLE_PNG), TAB_ICON);
        jobject cl = clicker(env, i + 1);
        if (cl) vcall(env, b, VW, "setOnClickListener", "(Landroid/view/View$OnClickListener;)V", cl);
        addw(env, side, b, -1, TAB_H, 0.0);
    }
    addf(env, sideF, side, -1, -1);
    addw(env, body, sideF, SIDE_W, -1, 0.0);

    jobject area = mk(env, FL, CTX, ctx);
    if (!area) return 0;
    vcall(env, area, VW, "setBackgroundColor", "(I)V", (jint)0xFF1A1A1Au);

    jobject pHome = label(env, ctx, TV, "Welcome to CorkScrew", 20.0);
    if (!pHome) return 0;
    vcall(env, pHome, TV, "setGravity", "(I)V", 17);
    vcall(env, pHome, VW, "setBackgroundColor", "(I)V", (jint)0xFF1A1A1Au);

    jobject pEdit = mk(env, LL, CTX, ctx);
    if (!pEdit) return 0;
    vcall(env, pEdit, LL, "setOrientation", "(I)V", 1);
    vcall(env, pEdit, VW, "setBackgroundColor", "(I)V", (jint)0xFF1A1A1Au);
    vcall(env, pEdit, VW, "setPadding", "(IIII)V", 14, 14, 14, 14);

    jobject sv = mk(env, "android/widget/ScrollView", CTX, ctx);
    if (!sv) return 0;
    rounded(env, sv, (jint)0xFF111111u, 20.0);
    vcall(env, sv, VW, "setClipToOutline", "(Z)V", 1);
    vcall(env, sv, "android/widget/ScrollView", "setFillViewport", "(Z)V", 1);

    jobject row = mk(env, LL, CTX, ctx);
    if (!row) return 0;
    vcall(env, row, LL, "setOrientation", "(I)V", 0);

    jobject gut = label(env, ctx, TV, "1", 15.0);
    if (!gut) return 0;
    mono(env, gut);
    vcall(env, gut, TV, "setTextColor", "(I)V", (jint)0xFF6A6A6Au);
    vcall(env, gut, TV, "setGravity", "(I)V", 53);
    vcall(env, gut, TV, "setIncludeFontPadding", "(Z)V", 0);
    vcall(env, gut, TV, "setMinWidth", "(I)V", 84);
    vcall(env, gut, VW, "setBackgroundColor", "(I)V", (jint)0xFF161616u);
    vcall(env, gut, VW, "setPadding", "(IIII)V", 12, 24, 16, 24);
    addw(env, row, gut, -2, -1, 0.0);

    jobject edit = label(env, ctx, "android/widget/EditText", "", 15.0);
    if (!edit) return 0;
    mono(env, edit);
    vcall(env, edit, TV, "setHint", "(Ljava/lang/CharSequence;)V", env->NewStringUTF("-- CorkScrew made by Nivalos with \xE2\x9D\xA4\xEF\xB8\x8F"));
    vcall(env, edit, TV, "setHintTextColor", "(I)V", (jint)0xFF777777u);
    vcall(env, edit, TV, "setGravity", "(I)V", 51);
    vcall(env, edit, TV, "setInputType", "(I)V", 0x20001);
    vcall(env, edit, TV, "setImeOptions", "(I)V", 0x12000000);
    vcall(env, edit, TV, "setHorizontallyScrolling", "(Z)V", 1);
    vcall(env, edit, TV, "setIncludeFontPadding", "(Z)V", 0);
    vcall(env, edit, VW, "setBackgroundColor", "(I)V", (jint)0);
    vcall(env, edit, VW, "setPadding", "(IIII)V", 16, 24, 24, 24);
    jobject watch = mk(env, "com/rokori/client/Watch", "()V");
    if (watch) vcall(env, edit, TV, "addTextChangedListener", "(Landroid/text/TextWatcher;)V", watch);
    addw(env, row, edit, 0, -1, 1.0);
    addf(env, sv, row, -1, -2);
    addw(env, pEdit, sv, -1, 0, 1.0);

    jobject bar = mk(env, LL, CTX, ctx);
    if (bar) {
        vcall(env, bar, LL, "setOrientation", "(I)V", 0);
        vcall(env, bar, VW, "setPadding", "(IIII)V", 0, 14, 0, 0);
        const char *bn[4] = { "Paste", "Clear", "Run Clipboard", "Run" };
        jint bcol[4] = { (jint)0xFF3A3A3Au, (jint)0xFF3A3A3Au, (jint)0xFF3949ABu, (jint)(0xFF000000u | ACCENT) };
        int bid[4] = { 8, 4, 9, 5 };
        for (int i = 0; i < 4; i++) {
            if (i) { jobject gap = mk(env, VW, CTX, ctx); if (gap) addw(env, bar, gap, 12, 1, 0.0); }
            jobject b = button(env, ctx, bn[i], bcol[i], bid[i]);
            if (b) addw(env, bar, b, 0, -2, 1.0);
        }
        addw(env, pEdit, bar, -1, -2, 0.0);
    }

    jobject pCon = mk(env, LL, CTX, ctx);
    if (!pCon) return 0;
    vcall(env, pCon, LL, "setOrientation", "(I)V", 1);
    vcall(env, pCon, VW, "setBackgroundColor", "(I)V", (jint)0xFF1A1A1Au);
    vcall(env, pCon, VW, "setPadding", "(IIII)V", 14, 14, 14, 14);

    jobject con = label(env, ctx, TV, "Welcome to CorkScrew\n", 13.0);
    if (!con) return 0;
    mono(env, con);
    vcall(env, con, TV, "setTextColor", "(I)V", (jint)0xFFCFCFCFu);
    vcall(env, con, TV, "setGravity", "(I)V", 51);
    rounded(env, con, (jint)0xFF111111u, 20.0);
    vcall(env, con, VW, "setPadding", "(IIII)V", 24, 24, 24, 24);
    jclass smc = env->FindClass("android/text/method/ScrollingMovementMethod");
    jmethodID gi = smc ? env->GetStaticMethodID(smc, "getInstance", "()Landroid/text/method/MovementMethod;") : nullptr;
    if (gi) {
        jobject mm = env->CallStaticObjectMethod(smc, gi);
        if (mm && !env->ExceptionCheck()) vcall(env, con, TV, "setMovementMethod", "(Landroid/text/method/MovementMethod;)V", mm);
    }
    env->ExceptionClear();
    addw(env, pCon, con, -1, 0, 1.0);

    jobject cbar = mk(env, LL, CTX, ctx);
    if (cbar) {
        vcall(env, cbar, LL, "setOrientation", "(I)V", 0);
        vcall(env, cbar, VW, "setPadding", "(IIII)V", 0, 14, 0, 0);
        const char *cn[3] = { "Copy", "Clear", "Stop" };
        jint ccol[3] = { (jint)0xFF3A3A3Au, (jint)0xFF3A3A3Au, (jint)0xFF8E2B2Bu };
        int cid[3] = { 10, 6, 12 };
        for (int i = 0; i < 3; i++) {
            if (i) { jobject cgap = mk(env, VW, CTX, ctx); if (cgap) addw(env, cbar, cgap, 12, 1, 0.0); }
            jobject cb = button(env, ctx, cn[i], ccol[i], cid[i]);
            if (cb) addw(env, cbar, cb, 0, -2, 1.0);
        }
        addw(env, pCon, cbar, -1, -2, 0.0);
    }

    addf(env, area, pHome, -1, -1);
    addf(env, area, pEdit, -1, -1);
    addf(env, area, pCon, -1, -1);
    vis(env, pEdit, 0);
    vis(env, pCon, 0);
    addw(env, body, area, 0, -1, 1.0);
    addw(env, inner, body, -1, 0, 1.0);

    jobject plp = mk(env, LP, "(IIIII)V", DEF_PW, DEF_PH, 2038, 40, -3);
    if (!plp) return 0;
    setI(env, plp, LP, "gravity", 51);
    setI(env, plp, LP, "x", 60);
    setI(env, plp, LP, "y", 150);
    setI(env, plp, LP, "softInputMode", 32);

    jobject pdrag = mk(env, "com/rokori/client/Drag", DRAGSIG, wm, plp, root);
    if (pdrag) vcall(env, head, VW, "setOnTouchListener", "(Landroid/view/View$OnTouchListener;)V", pdrag);

    g_ctx = env->NewGlobalRef(ctx);
    g_wm = env->NewGlobalRef(wm);
    g_btn = env->NewGlobalRef(btn);
    g_blp = env->NewGlobalRef(blp);
    g_panel = env->NewGlobalRef(root);
    g_plp = env->NewGlobalRef(plp);
    g_area = env->NewGlobalRef(area);
    g_hl = env->NewGlobalRef(hl);
    g_edit = env->NewGlobalRef(edit);
    g_gut = env->NewGlobalRef(gut);
    g_con = env->NewGlobalRef(con);
    g_pages[0] = env->NewGlobalRef(pHome);
    g_pages[1] = env->NewGlobalRef(pEdit);
    g_pages[2] = env->NewGlobalRef(pCon);
    return 1;
}

extern "C" {

JNIEXPORT void JNICALL
Java_com_roblox_client_ActivityNativeMain_show(JNIEnv *env, jclass cls, jobject ctx) {
    if (!g_vm) env->GetJavaVM(&g_vm);
    g_started++;
    if (!g_btn && !build(env, ctx)) { g_started--; return; }
    if (!g_attached) attach(env);
}

JNIEXPORT void JNICALL
Java_com_roblox_client_ActivityNativeMain_hide(JNIEnv *env, jclass cls, jobject ctx) {
    if (--g_started > 0 || !g_wm) return;
    g_started = 0;
    if (g_closing) { finishClose(env); return; }
    detach(env);
}

JNIEXPORT void JNICALL
Java_com_roblox_client_ActivityNativeMain_toggle(JNIEnv *env, jclass cls) {
    if (!g_panel || !g_attached || g_open || g_closing) return;
    int sw, sh;
    screen(env, &sw, &sh);
    if (sw > sh) { g_pw = sw * LAND_W / 100; g_ph = sh * LAND_H / 100; }
    else         { g_pw = sw * PORT_W / 100; g_ph = sh * PORT_H / 100; }
    setI(env, g_plp, LP, "width", g_pw);
    setI(env, g_plp, LP, "height", g_ph);
    int bx = getI(env, g_blp, LP, "x");
    int by = getI(env, g_blp, LP, "y");
    int px = clampi(bx, 0, sw - g_pw);
    int py = clampi(by, 0, sh - g_ph);
    g_pivx = bx - px;
    g_pivy = by - py;
    setI(env, g_plp, LP, "x", px);
    setI(env, g_plp, LP, "y", py);
    detach(env);
    g_open = 1;
    applyFocus(env);
    resetPages(env);
    vcall(env, g_panel, VW, "setPivotX", "(F)V", (double)g_pivx);
    vcall(env, g_panel, VW, "setPivotY", "(F)V", (double)g_pivy);
    vcall(env, g_panel, VW, "setScaleX", "(F)V", (double)BS / g_pw);
    vcall(env, g_panel, VW, "setScaleY", "(F)V", (double)BS / g_ph);
    vcall(env, g_panel, VW, "setAlpha", "(F)V", 0.0);
    g_attached = addv(env, g_panel, g_plp);
    if (g_attached) animTo(env, g_panel, 1.0, 1.0, 1.0, (jlong)220, nullptr);
}

JNIEXPORT void JNICALL
Java_com_roblox_client_ActivityNativeMain_closed(JNIEnv *env, jclass cls) {
    if (!g_closing) return;
    finishClose(env);
    if (g_started > 0) attach(env);
}

JNIEXPORT void JNICALL
Java_com_roblox_client_ActivityNativeMain_act(JNIEnv *env, jclass cls, jint id) {
    if (!g_panel) return;
    if (id == 0) {
        if (!g_open || g_closing || !g_attached) return;
        jobject run = mk(env, "com/rokori/client/Run", "()V");
        if (!run) { finishClose(env); attach(env); return; }
        g_closing = 1;
        animTo(env, g_panel, (double)BS / g_pw, (double)BS / g_ph, 0.0, (jlong)180, run);
        return;
    }
    if (id == 4) { vcall(env, g_edit, TV, "setText", "(Ljava/lang/CharSequence;)V", env->NewStringUTF("")); return; }
    if (id == 6) { vcall(env, g_con, TV, "setText", "(Ljava/lang/CharSequence;)V", env->NewStringUTF("")); return; }
    if (id == 7) { updateGutter(env); return; }
    if (id == 8) { pasteClip(env); return; }
    if (id == 9) { runClip(env); return; }
    if (id == 10) { copyConsole(env); return; }
    if (id == 11) { schedTick(env); return; }
    if (id == 12) { stopAll(env); return; }
    if (id == 5) {
        jobject cs = ocall(env, g_edit, TV, "getText", "()Ljava/lang/CharSequence;");
        jstring js = cs ? (jstring)ocall(env, cs, "java/lang/Object", "toString", "()Ljava/lang/String;") : nullptr;
        runString(env, js, "=editor");
        return;
    }
    if (id < 1 || id > 3 || id == g_tab) return;
    int old = g_tab;
    g_tab = id;
    switchTab(env, old, id);
    applyFocus(env);
}

}  /* extern "C" */
