#include "android.h"
#include <stdio.h>
#include <stdlib.h>

static JNIEnv *environment(ZxJavaService *h, int *attached) {
  JNIEnv *env = NULL;
  *attached = 0;
  if ((*h->vm)->GetEnv(h->vm, (void **)&env, JNI_VERSION_1_6) == JNI_OK) {
    return env;
  }
  if ((*h->vm)->AttachCurrentThread(h->vm, &env, NULL) != JNI_OK) {
    return NULL;
  }
  *attached = 1;
  return env;
}

typedef struct {
  ZxRuntime *runtime;
  ZxJavaService *service;
  ZxValue request, reply;
} JavaCall;

static void java_call(void *argument) {
  JavaCall *call = argument;
  ZxRuntime *r = call->runtime;
  ZxJavaService *h = call->service;
  ZxValue request = call->request;
  int attached;
  JNIEnv *env = environment(h, &attached);
  if (!env) {
    return;
  }
  jstring input =
      (*env)->NewString(env, request.heap->text, (jsize)request.heap->length);
  jstring output =
      input ? (*env)->CallObjectMethod(env, h->object, h->call, input) : NULL;
  int failed = (*env)->ExceptionCheck(env);
  if (failed) {
    (*env)->ExceptionClear(env);
  }
  ZxValue reply = zx_void();
  if (!failed && output) {
    const jchar *text = (*env)->GetStringChars(env, output, NULL);
    if (text) {
      reply = zx_string(r, text, (size_t)(*env)->GetStringLength(env, output));
      (*env)->ReleaseStringChars(env, output, text);
    } else if ((*env)->ExceptionCheck(env)) {
      (*env)->ExceptionClear(env);
    }
  }
  if (input) {
    (*env)->DeleteLocalRef(env, input);
  }
  if (output) {
    (*env)->DeleteLocalRef(env, output);
  }
  if (attached) {
    (*h->vm)->DetachCurrentThread(h->vm);
  }
  call->reply = reply;
}

/* The Java runtime throws StackOverflowError for calls made on a fiber stack,
   as from an async function, so every call runs on the thread's own stack. */
ZxValue zx_java_call(ZxRuntime *r, ZxJavaService *h, ZxValue request) {
  JavaCall call = {r, h, request, zx_void()};
  zx_call_on_thread_stack(java_call, &call);
  return call.reply;
}

void zx_java_dispose(void *state) {
  ZxJavaService *h = state;
  int attached;
  JNIEnv *env = environment(h, &attached);
  if (env) {
    (*env)->CallVoidMethod(env, h->object, h->close);
    if ((*env)->ExceptionCheck(env)) {
      (*env)->ExceptionClear(env);
    }
    (*env)->DeleteGlobalRef(env, h->object);
    if (attached) {
      (*h->vm)->DetachCurrentThread(h->vm);
    }
  }
  free(h);
}

/* A thread the program started itself, such as a love game's, sees only the
   system classes through FindClass; the app's classes come from its loader. */
static jclass app_class(JNIEnv *env, jobject context, const char *name) {
  jclass type = (*env)->FindClass(env, name);
  if (type || !context) {
    return type;
  }
  (*env)->ExceptionClear(env);
  jclass context_type = (*env)->GetObjectClass(env, context);
  jmethodID loader_of = (*env)->GetMethodID(env, context_type, "getClassLoader",
                                            "()Ljava/lang/ClassLoader;");
  jobject loader = (*env)->CallObjectMethod(env, context, loader_of);
  jclass loader_type = (*env)->FindClass(env, "java/lang/ClassLoader");
  jmethodID load = (*env)->GetMethodID(env, loader_type, "loadClass",
                                       "(Ljava/lang/String;)Ljava/lang/Class;");
  char dotted[256];
  snprintf(dotted, sizeof dotted, "%s", name);
  for (char *c = dotted; *c; c++) {
    *c = *c == '/' ? '.' : *c;
  }
  jstring binary = (*env)->NewStringUTF(env, dotted);
  type = loader && binary ? (*env)->CallObjectMethod(env, loader, load, binary) : NULL;
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    type = NULL;
  }
  (*env)->DeleteLocalRef(env, binary);
  (*env)->DeleteLocalRef(env, loader_type);
  (*env)->DeleteLocalRef(env, loader);
  (*env)->DeleteLocalRef(env, context_type);
  return type;
}

jclass zx_java_class(void *platform, const char *name) {
  ZxAndroidContext *context = platform;
  if (!context || !context->env) {
    zx_error("a Java class needs the Android context");
  }
  jclass type = app_class(context->env, context->application, name);
  if (!type) {
    zx_error("Java class is missing: %s", name);
  }
  return type;
}

static ZxJavaService *java_service(void *platform, const char *name, int needs_window) {
  ZxAndroidContext *context = platform;
  JNIEnv *env = context ? context->env : NULL;
  if (!env) {
    zx_error("Android Java service requires a JNI context");
  }
  ZxJavaService *h = calloc(1, sizeof *h);
  if (!h || (*env)->GetJavaVM(env, &h->vm) != JNI_OK) {
    zx_error("cannot initialize Java service");
  }
  jclass type = zx_java_class(platform, name);
  jmethodID constructor = (*env)->GetMethodID(
      env, type, "<init>",
      needs_window ? "(Landroid/content/Context;"
                     "Ljava/util/concurrent/atomic/AtomicReference;)V"
                   : "(Landroid/content/Context;)V");
  h->call =
      (*env)->GetMethodID(env, type, "call", "(Ljava/lang/String;)Ljava/lang/String;");
  h->close = (*env)->GetMethodID(env, type, "close", "()V");
  if (!constructor || !h->call || !h->close) {
    zx_error("invalid Java service class: %s", name);
  }
  jobject object =
      needs_window ? (*env)->NewObject(env, type, constructor, context->application,
                                       context->window)
                   : (*env)->NewObject(env, type, constructor, context->application);
  if (!object) {
    zx_error("cannot initialize Java service: %s", name);
  }
  h->object = (*env)->NewGlobalRef(env, object);
  (*env)->DeleteLocalRef(env, object);
  (*env)->DeleteLocalRef(env, type);
  if (!h->object) {
    zx_error("cannot retain Java service: %s", name);
  }
  return h;
}

ZxJavaService *zx_java_service(void *platform, const char *name) {
  return java_service(platform, name, 0);
}

ZxJavaService *zx_java_window_service(void *platform, const char *name) {
  return java_service(platform, name, 1);
}
