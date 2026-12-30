package com.unitedone.core

/**
 * Kotlin surface for the UnitedOne native core (libunitedone_jni.so).
 * Every method returns null on success or a human readable error string.
 */
object UnitedOneNative {
    init {
        System.loadLibrary("unitedone_jni")
    }

    external fun nativeCreate(): Long
    external fun nativeDestroy(handle: Long)

    external fun nativeLoadOffsetsJson(handle: Long, json: String): String?
    external fun nativeOffsetsJson(handle: Long): String?

    external fun nativeAttachPid(handle: Long, pid: Int): String?
    external fun nativeAttachSelf(handle: Long): String?
    external fun nativeIsAttached(handle: Long): Boolean
    external fun nativeMainBase(handle: Long): Long

    external fun nativeDataModel(handle: Long): Long
    external fun nativeScriptContext(handle: Long): Long
    external fun nativePlaceId(handle: Long): Long
    external fun nativeGameLoaded(handle: Long): Boolean

    external fun nativeInstanceName(handle: Long, instance: Long): String?
    external fun nativeInstanceParent(handle: Long, instance: Long): Long
    external fun nativeInstanceChildren(handle: Long, instance: Long): LongArray
    external fun nativeFindFirstChild(handle: Long, instance: Long, name: String, recursive: Boolean): Long

    external fun nativeTaskJobCount(handle: Long): Int
    external fun nativeTaskJobName(handle: Long, index: Int): String?

    external fun nativeExecute(handle: Long, source: String, chunkName: String): String?
    external fun nativeSetIdentity(handle: Long, identity: Int): String?
    external fun nativeGetIdentity(handle: Long): Int

    external fun nativeSetWorkspace(handle: Long, directory: String): String?
    external fun nativeReadFile(handle: Long, path: String): String?
    external fun nativeWriteFile(handle: Long, path: String, data: String, append: Boolean): String?
    external fun nativeDeleteFile(handle: Long, path: String): String?
    external fun nativeMakeFolder(handle: Long, path: String): String?
    external fun nativeDeleteFolder(handle: Long, path: String): String?
    external fun nativeFileExists(handle: Long, path: String): Int
    external fun nativeListFiles(handle: Long, path: String): String?

    external fun nativeSetClipboard(handle: Long, text: String): String?
    external fun nativeGetClipboard(handle: Long): String?
    external fun nativeHttpRequest(handle: Long, method: String, url: String, headersJson: String?, body: String?): String?
}
