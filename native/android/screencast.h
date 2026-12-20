// JNI for org.lineageos.pcwayland.ScreenCastNative: the Android end of a screen cast's socket (BRIDGE.md, "The
// cast socket"). ScreenCastSession calls it on its own threads; nothing here touches the compositor.
#pragma once

#include <jni.h>

namespace pcwl {

// Registers ScreenCastNative's methods; false when the class is not there (the compositor runs without casts).
bool registerScreenCast(JNIEnv* env);

}  // namespace pcwl
