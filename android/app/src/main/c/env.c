// env.c -- GameActivity.set(): setenv() for the engine and libsts2.so.
//
// MIT license; see LICENSE.

#include <jni.h>
#include <stdlib.h>

JNIEXPORT void JNICALL Java_io_github_sts2switch_GameActivity_set(JNIEnv *env, jclass type, jstring name, jstring value) {
	(void)type;
	const char *n = (*env)->GetStringUTFChars(env, name, NULL);
	const char *v = (*env)->GetStringUTFChars(env, value, NULL);
	if (n && v) setenv(n, v, 1);
	if (v) (*env)->ReleaseStringUTFChars(env, value, v);
	if (n) (*env)->ReleaseStringUTFChars(env, name, n);
}