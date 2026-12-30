-keep class org.jay.lspatch.metaloader.LSPAppComponentFactoryStub {
    public static byte[] dex;
    <init>();
}
-repackageclasses org.jay.lspatch.metaloader
-dontwarn androidx.annotation.NonNull
-dontwarn androidx.annotation.Nullable
-dontwarn androidx.annotation.VisibleForTesting
