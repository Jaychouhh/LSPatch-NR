package org.lsposed.lspatch.loader;

import android.app.ActivityThread;
import android.app.LoadedApk;
import android.content.res.XResources;
import android.util.Log;

import de.robv.android.xposed.XposedBridge;
import de.robv.android.xposed.XposedInit;
import de.robv.android.xposed.callbacks.XC_LoadPackage;

public class LSPLoader {
    private static final String TAG = "LSPatch-NR";

    private static final class ResourceRegistrar {
        static void register(String packageName, String resDir) {
            XResources.setPackageNameForResDir(packageName, resDir);
        }
    }

    public static void initModules(LoadedApk loadedApk) {
        String packageName = loadedApk.getPackageName();
        XposedInit.loadedPackagesInProcess.add(packageName);
        if (!XposedInit.disableResources) {
            try {
                ResourceRegistrar.register(packageName, loadedApk.getResDir());
            } catch (Throwable t) {
                Log.w(TAG, "Failed to register res dir for XResources; legacy resource hooking disabled", t);
                XposedInit.disableResources = true;
            }
        }
        XC_LoadPackage.LoadPackageParam lpparam = new XC_LoadPackage.LoadPackageParam(
                XposedBridge.sLoadedPackageCallbacks);
        lpparam.packageName = packageName;
        lpparam.processName = ActivityThread.currentProcessName();
        lpparam.classLoader = loadedApk.getClassLoader();
        lpparam.appInfo = loadedApk.getApplicationInfo();
        lpparam.isFirstApplication = true;
        XC_LoadPackage.callAll(lpparam);
    }
}
