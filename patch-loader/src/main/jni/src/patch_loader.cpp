/*
 * This file is part of LSPosed.
 *
 * LSPosed is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * LSPosed is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with LSPosed.  If not, see <https://www.gnu.org/licenses/>.
 *
 * Copyright (C) 2022 LSPosed Contributors
 */

//
// Created by Nullptr on 2022/3/17.
//

#include "patch_loader.h"

#include <string>

#include "art/runtime/jit/profile_saver.h"
#include "art/runtime/oat_file_manager.h"
#include "dex_builder.h"
#include "elf_util.h"
// LSPatch-NR: SigBypass removed
#include "native_util.h"
#include "symbol_cache.h"
#include "utils/jni_helper.hpp"

using namespace lsplant;

namespace lspd {

namespace {
ScopedLocalRef<jobject> BuildDummySuperClassLoader(JNIEnv* env, jobject stub_classloader,
                                                    jclass in_memory_classloader,
                                                    jmethodID mid_init) {
    std::string res_class_name = "android.content.res.Resources";
    std::string ta_class_name = "android.content.res.TypedArray";

    auto class_class = JNI_FindClass(env, "java/lang/Class");
    auto class_resources = JNI_FindClass(env, "android/content/res/Resources");
    auto class_typed_array = JNI_FindClass(env, "android/content/res/TypedArray");
    auto mid_get_name =
        class_class ? JNI_GetMethodID(env, class_class, "getName", "()Ljava/lang/String;") : nullptr;

    bool res_inheritable = false;
    bool ta_inheritable = false;

    if (class_resources && mid_get_name) {
        auto mid_get_system = JNI_GetStaticMethodID(
            env, class_resources, "getSystem", "()Landroid/content/res/Resources;");
        if (mid_get_system) {
            auto sys_res = JNI_CallStaticObjectMethod(env, class_resources, mid_get_system);
            if (sys_res) {
                auto actual_res_class = JNI_GetObjectClass(env, sys_res);
                if (actual_res_class) {
                    if (auto name_jstr = JNI_Cast<jstring>(
                            JNI_CallObjectMethod(env, actual_res_class, mid_get_name))) {
                        JUTFString name_utf(name_jstr);
                        if (name_utf) res_class_name = name_utf.get();
                    }
                    res_inheritable = lsplant::MakeClassInheritable(env, actual_res_class.get());
                }

                if (class_typed_array) {
                    jmethodID mid_get_id = env->GetMethodID(
                        class_resources.get(), "getIdentifier",
                        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)I");
                    jmethodID mid_obtain_ta = env->GetMethodID(
                        class_resources.get(), "obtainTypedArray",
                        "(I)Landroid/content/res/TypedArray;");
                    if (env->ExceptionCheck()) env->ExceptionClear();
                    if (mid_get_id && mid_obtain_ta) {
                        auto res_name = JNI_NewStringUTF(env, "preloaded_drawables");
                        auto res_type = JNI_NewStringUTF(env, "array");
                        auto res_pkg = JNI_NewStringUTF(env, "android");
                        jint array_id = env->CallIntMethod(sys_res.get(), mid_get_id, res_name.get(),
                                                           res_type.get(), res_pkg.get());
                        if (env->ExceptionCheck()) {
                            env->ExceptionClear();
                            array_id = 0;
                        }
                        if (array_id != 0) {
                            jobject raw_ta =
                                env->CallObjectMethod(sys_res.get(), mid_obtain_ta, array_id);
                            if (env->ExceptionCheck()) {
                                env->ExceptionClear();
                                raw_ta = nullptr;
                            }
                            if (raw_ta) {
                                ScopedLocalRef<jobject> ta(env, raw_ta);
                                auto actual_ta_class = JNI_GetObjectClass(env, ta);
                                if (actual_ta_class) {
                                    if (auto ta_jstr = JNI_Cast<jstring>(JNI_CallObjectMethod(
                                            env, actual_ta_class, mid_get_name))) {
                                        JUTFString ta_utf(ta_jstr);
                                        if (ta_utf) ta_class_name = ta_utf.get();
                                    }
                                    ta_inheritable =
                                        lsplant::MakeClassInheritable(env, actual_ta_class.get());
                                }
                                auto mid_recycle = JNI_GetMethodID(env, class_typed_array, "recycle", "()V");
                                if (mid_recycle) {
                                    JNI_CallVoidMethod(env, ta, mid_recycle);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    if (!res_inheritable && class_resources) {
        lsplant::MakeClassInheritable(env, class_resources.get());
    }
    if (!ta_inheritable && class_typed_array) {
        lsplant::MakeClassInheritable(env, class_typed_array.get());
    }

    using namespace startop::dex;
    DexBuilder dex_file;
    ClassBuilder xresource_builder{dex_file.MakeClass("xposed.dummy.XResourcesSuperClass")};
    xresource_builder.setSuperClass(TypeDescriptor::FromClassname(res_class_name));

    ClassBuilder xtypearray_builder{dex_file.MakeClass("xposed.dummy.XTypedArraySuperClass")};
    xtypearray_builder.setSuperClass(TypeDescriptor::FromClassname(ta_class_name));

    slicer::MemView image{dex_file.CreateImage()};
    auto dummy_dex_buffer = env->NewDirectByteBuffer(const_cast<void*>(image.ptr()), image.size());
    if (!dummy_dex_buffer) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return ScopedLocalRef<jobject>(env, nullptr);
    }

    auto super_loader =
        JNI_NewObject(env, in_memory_classloader, mid_init, dummy_dex_buffer, stub_classloader);
    env->DeleteLocalRef(dummy_dex_buffer);

    if (super_loader) {
        auto mid_load_class = JNI_GetMethodID(env, in_memory_classloader, "loadClass",
                                              "(Ljava/lang/String;)Ljava/lang/Class;");
        if (mid_load_class) {
            auto c1 = JNI_CallObjectMethod(env, super_loader, mid_load_class,
                                           JNI_NewStringUTF(env, "xposed.dummy.XResourcesSuperClass"));
            auto c2 = JNI_CallObjectMethod(env, super_loader, mid_load_class,
                                           JNI_NewStringUTF(env, "xposed.dummy.XTypedArraySuperClass"));
            if (!c1 || !c2) {
                LOGW("Pre-loading dummy super classes failed (res={}, ta={})", res_class_name,
                     ta_class_name);
                super_loader.reset();
            } else {
                LOGD("Prepared dummy super loader (res={}, ta={})", res_class_name, ta_class_name);
            }
        }
    }
    return super_loader;
}
}  // namespace

void PatchLoader::LoadDex(JNIEnv* env, Context::PreloadedDex&& dex) {
    auto stub = JNI_FindClass(env, "org/jay/lspatch/metaloader/LSPAppComponentFactoryStub");
    if (!stub) [[unlikely]] {
        LOGE("LSPAppComponentFactoryStub not found!!!");
        return;
    }
    auto class_class = JNI_FindClass(env, "java/lang/Class");
    auto mid_get_classloader =
        JNI_GetMethodID(env, class_class, "getClassLoader", "()Ljava/lang/ClassLoader;");
    auto stub_classloader = JNI_CallObjectMethod(env, stub, mid_get_classloader);

    if (!stub_classloader) [[unlikely]] {
        LOGE("getStubClassLoader failed!!!");
        return;
    }

    auto in_memory_classloader = JNI_FindClass(env, "dalvik/system/InMemoryDexClassLoader");
    auto mid_init = JNI_GetMethodID(env, in_memory_classloader, "<init>",
                                    "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
    auto super_loader =
        BuildDummySuperClassLoader(env, stub_classloader.get(), in_memory_classloader.get(), mid_init);
    jobject framework_parent = super_loader ? super_loader.get() : stub_classloader.get();

    auto dex_buffer = env->NewDirectByteBuffer(dex.data(), dex.size());
    if (!dex_buffer) [[unlikely]] {
        if (env->ExceptionCheck()) env->ExceptionClear();
        LOGE("NewDirectByteBuffer failed!!!");
        return;
    }
    if (auto my_cl =
            JNI_NewObject(env, in_memory_classloader, mid_init, dex_buffer, framework_parent)) {
        inject_class_loader_ = JNI_NewGlobalRef(env, my_cl);
    } else {
        LOGE("InMemoryDexClassLoader creation failed!!!");
        env->DeleteLocalRef(dex_buffer);
        return;
    }

    env->DeleteLocalRef(dex_buffer);
}

void PatchLoader::InitArtHooker(JNIEnv* env, const InitInfo& initInfo) {
    Context::InitArtHooker(env, initInfo);
    handler = initInfo;
    art::ProfileSaver::DisableInline(initInfo);
    art::FileManager::DisableBackgroundVerification(initInfo);
}

void PatchLoader::InitHooks(JNIEnv* env) {
    Context::InitHooks(env);
    // LSPatch-NR: RegisterBypass removed
}

void PatchLoader::SetupEntryClass(JNIEnv* env) {
    if (auto entry_class = FindClassFromLoader(env, GetCurrentClassLoader(),
                                               "org.lsposed.lspatch.loader.LSPApplication")) {
        entry_class_ = JNI_NewGlobalRef(env, entry_class);
    }
}

void PatchLoader::Load(JNIEnv* env) {
    /* InitSymbolCache(nullptr); */
    lsplant::InitInfo initInfo{
        .inline_hooker =
            [](auto t, auto r) {
                void* bk = nullptr;
                return HookInline(t, r, &bk) == 0 ? bk : nullptr;
            },
        .inline_unhooker = [](auto t) { return UnhookInline(t) == 0; },
        .art_symbol_resolver = [](auto symbol) { return GetArt()->getSymbAddress(symbol); },
        .art_symbol_prefix_resolver =
            [](auto symbol) { return GetArt()->getSymbPrefixFirstAddress(symbol); },
    };

    auto stub = JNI_FindClass(env, "org/jay/lspatch/metaloader/LSPAppComponentFactoryStub");
    if (!stub) [[unlikely]] {
        LOGE("LSPAppComponentFactoryStub not found in Load");
        return;
    }
    auto dex_field = JNI_GetStaticFieldID(env, stub, "dex", "[B");
    if (!dex_field) [[unlikely]] {
        LOGE("LSPAppComponentFactoryStub.dex field not found");
        return;
    }

    ScopedLocalRef<jbyteArray> array = JNI_GetStaticObjectField(env, stub, dex_field);
    if (!array) [[unlikely]] {
        LOGE("LSPAppComponentFactoryStub.dex is null");
        return;
    }
    jbyte* dex_bytes = env->GetByteArrayElements(array.get(), nullptr);
    if (!dex_bytes) [[unlikely]] {
        if (env->ExceptionCheck()) env->ExceptionClear();
        LOGE("GetByteArrayElements failed for dex");
        return;
    }
    auto dex = PreloadedDex{dex_bytes, static_cast<size_t>(JNI_GetArrayLength(env, array))};

    InitArtHooker(env, initInfo);
    LoadDex(env, std::move(dex));
    env->ReleaseByteArrayElements(array.get(), dex_bytes, JNI_ABORT);
    InitHooks(env);

    GetArt(true);

    SetupEntryClass(env);
    FindAndCall(env, "onLoad", "()V");
}
}  // namespace lspd
