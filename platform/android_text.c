// GDI text on Android: glyphs drawn by android.graphics (Paint/Canvas) through JNI, so the system
// fonts (including CJK fallback) are used. Called from guest threads, which get attached to the VM.
#include "text_raster.h"
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

JavaVM *text_jvm;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static jclass cPaint, cCanvas, cBitmap, cMetrics;
static jmethodID mPaintNew, mSetTypeface, mSetTextSize, mGetMetrics, mMeasure, mSetLocale, mCanvasNew, mDrawText,
    mCreateBitmap, mErase, mRowBytes, mCopyOut;
static jfieldID fAscent, fDescent;

typedef struct { FontDesc fd; jobject paint; float ascent; int cell; } Font;
static Font fonts[16];
static int nfonts;
static jobject bitmap, canvas;
static int bm_w, bm_h, bm_row;

static JNIEnv *env_get(void) {
    JNIEnv *e = NULL;
    if (!text_jvm) return NULL;
    if ((*text_jvm)->GetEnv(text_jvm, (void **)&e, JNI_VERSION_1_6) == JNI_EDETACHED)
        if ((*text_jvm)->AttachCurrentThread(text_jvm, &e, NULL)) return NULL;
    return e;
}
static int check(JNIEnv *e, const char *what) {
    if (!(*e)->ExceptionCheck(e)) return 0;
    (*e)->ExceptionDescribe(e); (*e)->ExceptionClear(e);
    fprintf(stderr, "[text] Java exception in %s\n", what);
    return 1;
}
static jclass gclass(JNIEnv *e, const char *n) { jclass l = (*e)->FindClass(e, n); jclass g = (*e)->NewGlobalRef(e, l); (*e)->DeleteLocalRef(e, l); return g; }

static int init(JNIEnv *e) {
    static int done;
    if (done) return done > 0;
    done = -1;
    cPaint = gclass(e, "android/graphics/Paint"); cCanvas = gclass(e, "android/graphics/Canvas");
    cBitmap = gclass(e, "android/graphics/Bitmap"); cMetrics = gclass(e, "android/graphics/Paint$FontMetrics");
    if (check(e, "FindClass")) return 0;
    mPaintNew = (*e)->GetMethodID(e, cPaint, "<init>", "(I)V");
    mSetTypeface = (*e)->GetMethodID(e, cPaint, "setTypeface", "(Landroid/graphics/Typeface;)Landroid/graphics/Typeface;");
    mSetTextSize = (*e)->GetMethodID(e, cPaint, "setTextSize", "(F)V");
    mGetMetrics = (*e)->GetMethodID(e, cPaint, "getFontMetrics", "()Landroid/graphics/Paint$FontMetrics;");
    mMeasure = (*e)->GetMethodID(e, cPaint, "measureText", "(Ljava/lang/String;)F");
    mSetLocale = (*e)->GetMethodID(e, cPaint, "setTextLocale", "(Ljava/util/Locale;)V");
    mCanvasNew = (*e)->GetMethodID(e, cCanvas, "<init>", "(Landroid/graphics/Bitmap;)V");
    mDrawText = (*e)->GetMethodID(e, cCanvas, "drawText", "(Ljava/lang/String;FFLandroid/graphics/Paint;)V");
    mCreateBitmap = (*e)->GetStaticMethodID(e, cBitmap, "createBitmap", "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;");
    mErase = (*e)->GetMethodID(e, cBitmap, "eraseColor", "(I)V");
    mRowBytes = (*e)->GetMethodID(e, cBitmap, "getRowBytes", "()I");
    mCopyOut = (*e)->GetMethodID(e, cBitmap, "copyPixelsToBuffer", "(Ljava/nio/Buffer;)V");
    fAscent = (*e)->GetFieldID(e, cMetrics, "ascent", "F");
    fDescent = (*e)->GetFieldID(e, cMetrics, "descent", "F");
    if (check(e, "GetMethodID")) return 0;
    done = 1;
    return 1;
}

static void metrics(JNIEnv *e, jobject paint, float *asc, float *desc) {
    jobject m = (*e)->CallObjectMethod(e, paint, mGetMetrics);
    *asc = (*e)->GetFloatField(e, m, fAscent); *desc = (*e)->GetFloatField(e, m, fDescent);
    (*e)->DeleteLocalRef(e, m);
}

static Font *font_for(JNIEnv *e, const FontDesc *fd) {
    for (int i = 0; i < nfonts; i++) if (!memcmp(&fonts[i].fd, fd, sizeof *fd)) return &fonts[i];
    if (nfonts == 16) return &fonts[15];
    Font *f = &fonts[nfonts];
    (*e)->PushLocalFrame(e, 16);
    jobject p = (*e)->NewObject(e, cPaint, mPaintNew, 1 /* ANTI_ALIAS_FLAG */);
    jclass cTf = (*e)->FindClass(e, "android/graphics/Typeface");
    jobject base = (*e)->GetStaticObjectField(e, cTf, (*e)->GetStaticFieldID(e, cTf, "SANS_SERIF", "Landroid/graphics/Typeface;"));
    jmethodID create = (*e)->GetStaticMethodID(e, cTf, "create", "(Landroid/graphics/Typeface;IZ)Landroid/graphics/Typeface;");
    int weight = fd->weight > 0 ? fd->weight : 400;
    jobject tf = (*e)->CallStaticObjectMethod(e, cTf, create, base, weight, (jboolean)(fd->italic != 0));
    (*e)->CallObjectMethod(e, p, mSetTypeface, tf);
    const char *tag = fd->charset == 128 ? "ja-JP" : fd->charset == 134 ? "zh-CN" : fd->charset == 136 ? "zh-TW" : fd->charset == 129 ? "ko-KR" : "en-US";
    jclass cLoc = (*e)->FindClass(e, "java/util/Locale");
    jobject loc = (*e)->CallStaticObjectMethod(e, cLoc, (*e)->GetStaticMethodID(e, cLoc, "forLanguageTag", "(Ljava/lang/String;)Ljava/util/Locale;"),
                                               (*e)->NewStringUTF(e, tag));
    (*e)->CallVoidMethod(e, p, mSetLocale, loc);
    // Windows: height > 0 is the cell height (ascent + descent), < 0 the em size
    int h = fd->height ? fd->height : 16;
    float size = (float)(h < 0 ? -h : h), asc, desc;
    if (h > 0) {
        (*e)->CallVoidMethod(e, p, mSetTextSize, 100.0f);
        metrics(e, p, &asc, &desc);
        size = 100.0f * (float)h / (desc - asc);
    }
    (*e)->CallVoidMethod(e, p, mSetTextSize, size);
    metrics(e, p, &asc, &desc);
    if (check(e, "font setup")) { (*e)->PopLocalFrame(e, NULL); return NULL; }
    f->fd = *fd;
    f->paint = (*e)->NewGlobalRef(e, p);
    f->ascent = asc;
    f->cell = h > 0 ? h : (int)(desc - asc + 0.999f);
    (*e)->PopLocalFrame(e, NULL);
    fprintf(stderr, "[text] font weight %d charset %d height %d -> size %.2f ascent %.2f cell %d\n", weight, fd->charset, fd->height, size, asc, f->cell);
    nfonts++;
    return f;
}

static int measure(const FontDesc *fd, const uint16_t *s, int n, int *cell_h) {
    JNIEnv *e = env_get();
    if (!e) return 0;
    pthread_mutex_lock(&lock);
    int w = 0;
    Font *f = init(e) ? font_for(e, fd) : NULL;
    if (f) {
        (*e)->PushLocalFrame(e, 4);
        jstring str = (*e)->NewString(e, s, n);
        float fw = (*e)->CallFloatMethod(e, f->paint, mMeasure, str);
        (*e)->PopLocalFrame(e, NULL);
        check(e, "measureText");
        w = (int)(fw + 0.5f);
        *cell_h = f->cell;
    }
    pthread_mutex_unlock(&lock);
    return w;
}

static void draw(const FontDesc *fd, const uint16_t *s, int n, uint8_t *alpha, int bw, int bh, int x, int y) {
    JNIEnv *e = env_get();
    if (!e) return;
    pthread_mutex_lock(&lock);
    Font *f = init(e) ? font_for(e, fd) : NULL;
    if (f) {
        (*e)->PushLocalFrame(e, 16);
        if (bw != bm_w || bh != bm_h) {
            if (bitmap) { (*e)->DeleteGlobalRef(e, bitmap); (*e)->DeleteGlobalRef(e, canvas); }
            jclass cCfg = (*e)->FindClass(e, "android/graphics/Bitmap$Config");
            jobject a8 = (*e)->GetStaticObjectField(e, cCfg, (*e)->GetStaticFieldID(e, cCfg, "ALPHA_8", "Landroid/graphics/Bitmap$Config;"));
            bitmap = (*e)->NewGlobalRef(e, (*e)->CallStaticObjectMethod(e, cBitmap, mCreateBitmap, bw, bh, a8));
            canvas = (*e)->NewGlobalRef(e, (*e)->NewObject(e, cCanvas, mCanvasNew, bitmap));
            bm_w = bw; bm_h = bh; bm_row = (*e)->CallIntMethod(e, bitmap, mRowBytes);
        }
        (*e)->CallVoidMethod(e, bitmap, mErase, 0);
        jstring str = (*e)->NewString(e, s, n);
        (*e)->CallVoidMethod(e, canvas, mDrawText, str, (float)x, (float)y - f->ascent, f->paint);
        size_t sz = (size_t)bm_row * (size_t)bh;
        uint8_t *buf = malloc(sz);
        jobject bb = (*e)->NewDirectByteBuffer(e, buf, (jlong)sz);
        (*e)->CallVoidMethod(e, bitmap, mCopyOut, bb);
        if (!check(e, "drawText"))
            for (int r = 0; r < bh; r++) memcpy(alpha + (size_t)r * (size_t)bw, buf + (size_t)r * (size_t)bm_row, (size_t)bw);
        free(buf);
        (*e)->PopLocalFrame(e, NULL);
    }
    pthread_mutex_unlock(&lock);
}

void android_text_init(JavaVM *vm) {
    text_jvm = vm;
    text_measure = measure;
    text_draw = draw;
}
