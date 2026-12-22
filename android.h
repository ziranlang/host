#ifndef ZIRAN_HOST_ANDROID_H
#define ZIRAN_HOST_ANDROID_H
#include "services.h"
#include <jni.h>

// Borrowed during prepare only. Providers retain their own global references.
typedef struct {
  JNIEnv *env;
  jobject application;
  jobject window;
} ZxAndroidContext;

typedef struct {
  JavaVM *vm;
  jobject object;
  jmethodID call, close;
} ZxJavaService;

/* The class NAME ("package/Name") of the app or the system, from any thread, as a
   local reference. Only during prepare, with the context given to it. */
jclass zx_java_class(void *, const char *name);
ZxJavaService *zx_java_service(void *, const char *);
ZxJavaService *zx_java_window_service(void *, const char *);
ZxValue zx_java_call(ZxRuntime *, ZxJavaService *, ZxValue);
void zx_java_dispose(void *);
#endif
