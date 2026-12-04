#pragma once
#include <cstdint>
#define JNIEXPORT
#define JNICALL
#define JNI_TRUE 1
#define JNI_FALSE 0
using jint=int;using jlong=int64_t;using jboolean=unsigned char;using jfloat=float;using jdouble=double;using jshort=short;
using jclass=void*;using jstring=void*;using jintArray=void*;using jfloatArray=void*;using jshortArray=void*;
struct JNIEnv {
 int GetArrayLength(void*);void GetFloatArrayRegion(void*,int,int,float*);void GetIntArrayRegion(void*,int,int,int*);
 short* GetShortArrayElements(void*,void*);const char* GetStringUTFChars(void*,void*);
 void ReleaseShortArrayElements(void*,short*,int);void ReleaseStringUTFChars(void*,const char*);
 void* NewIntArray(int);void* NewStringUTF(const char*);void SetIntArrayRegion(void*,int,int,const int*);
};
