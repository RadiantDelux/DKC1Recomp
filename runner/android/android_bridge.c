/* JNI calls from the SDL host into DKC1Activity (the app's SDLActivity
 * subclass). They run on SDL's main thread, which SDL has attached to the
 * Java VM. */
#include "android_bridge.h"

#include <SDL.h>
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static jmethodID Method(JNIEnv *env, jobject activity, const char *name,
                        const char *signature, jclass *out_class) {
  jclass cls = (*env)->GetObjectClass(env, activity);
  jmethodID id = cls ? (*env)->GetMethodID(env, cls, name, signature) : NULL;
  if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
  *out_class = cls;
  return id;
}

char *Dkc1AndroidPickFile(const char *dir) {
  JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
  jobject activity = (jobject)SDL_AndroidGetActivity();
  if (!env || !activity) return NULL;
  char *result = NULL;
  jclass cls;
  jmethodID pick = Method(env, activity, "pickRom", "(Ljava/lang/String;)Ljava/lang/String;", &cls);
  if (pick) {
    jstring jdir = (*env)->NewStringUTF(env, dir ? dir : "");
    jstring path = (jstring)(*env)->CallObjectMethod(env, activity, pick, jdir);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (path) {
      const char *utf = (*env)->GetStringUTFChars(env, path, NULL);
      if (utf && *utf) result = strdup(utf);
      if (utf) (*env)->ReleaseStringUTFChars(env, path, utf);
      (*env)->DeleteLocalRef(env, path);
    }
    (*env)->DeleteLocalRef(env, jdir);
  }
  if (cls) (*env)->DeleteLocalRef(env, cls);
  (*env)->DeleteLocalRef(env, activity);
  return result;
}

int Dkc1AndroidSafeAreaInsets(float out[4]) {
  out[0] = out[1] = out[2] = out[3] = 0;
  JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
  jobject activity = (jobject)SDL_AndroidGetActivity();
  if (!env || !activity) return 0;
  int ok = 0;
  jclass cls;
  jmethodID get = Method(env, activity, "safeInsets", "()[I", &cls);
  if (get) {
    jintArray array = (jintArray)(*env)->CallObjectMethod(env, activity, get);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (array && (*env)->GetArrayLength(env, array) == 4) {
      jint v[4];
      (*env)->GetIntArrayRegion(env, array, 0, 4, v);
      for (int i = 0; i < 4; i++) out[i] = (float)v[i];
      ok = 1;
    }
    if (array) (*env)->DeleteLocalRef(env, array);
  }
  if (cls) (*env)->DeleteLocalRef(env, cls);
  (*env)->DeleteLocalRef(env, activity);
  return ok;
}

const char *Dkc1AndroidBundledDir(void) {
  static char dir[1024];
  const char *internal = SDL_AndroidGetInternalStoragePath();
  if (!internal) return NULL;
  snprintf(dir, sizeof dir, "%s/bundled/", internal);
  return dir;
}
