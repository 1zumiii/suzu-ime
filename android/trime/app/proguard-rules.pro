# Add project specific ProGuard rules here.
# You can control the set of applied configuration files using the
# proguardFiles setting in build.gradle.
#
# For more details, see
#   http://developer.android.com/guide/developing/tools/proguard.html

# disable obfuscation
-dontobfuscate

# Keep JNI interface
-keep class com.osfans.trime.core.* { *; }
-keep class rikka.shizuku.** { *; }
# 光标上文的 JNI 入口在 libsuzu_jni.so 里，按类名和方法名查找
-keep class com.osfans.trime.suzu.SuzuAppContext { *; }
# 选错修正建议的 JNI 入口（nativeTake、nativeScore）同在 libsuzu_jni.so 里
-keep class com.osfans.trime.suzu.SuzuFix { *; }
# 设备同步的 JNI 入口与回调（syncUserData、onEvent）
-keep class com.osfans.trime.suzu.sync.SyncNative { *; }
# WebDAV 同步的 JNI 入口与回调（Port）
-keep class com.osfans.trime.suzu.sync.webdav.RemoteNative { *; }
-keep class com.osfans.trime.suzu.sync.webdav.RemoteNative$Port { *; }
-keep class * implements com.osfans.trime.suzu.sync.webdav.RemoteNative$Port { *; }

# remove kotlin null checks
-assumenosideeffects class kotlin.jvm.internal.Intrinsics {
    static void checkNotNull(...);
    static void checkExpressionValueIsNotNull(...);
    static void checkNotNullExpressionValue(...);
    static void checkReturnedValueIsNotNull(...);
    static void checkFieldIsNotNull(...);
    static void checkParameterIsNotNull(...);
    static void checkNotNullParameter(...);
}

# Uncomment this to preserve the line number information for
# debugging stack traces.
-keepattributes SourceFile,LineNumberTable

# If you keep the line number information, uncomment this to
# hide the original source file name.
#-renamesourcefileattribute SourceFile
