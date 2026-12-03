// Editor-only: builds the Quest APK (not part of the game).
// Menu: Gilla > Build Quest APK. Or from the command line: -executeMethod GillaBuild.Apk
using System.IO;
using System.Linq;
using UnityEditor;
using UnityEditor.Build;
using UnityEditor.Build.Reporting;
using UnityEngine;

public static class GillaBuild
{
    public static readonly string Output = Path.GetFullPath(Path.Combine(Application.dataPath, "..", "Build", "GillaRedux-Xbox.apk"));

    // Unity Build Automation invokes this hook before its own player export.
    // Do not call BuildPipeline.BuildPlayer here or change cloud signing credentials.
    public static void PrepareCloud()
    {
        if (EditorUserBuildSettings.activeBuildTarget != BuildTarget.Android)
            throw new BuildFailedException("Xbox cloud build must target Android.");

        PlayerSettings.SetScriptingBackend(NamedBuildTarget.Android, ScriptingImplementation.IL2CPP);
        PlayerSettings.Android.targetArchitectures = AndroidArchitecture.ARM64;
        PlayerSettings.Android.minSdkVersion = AndroidSdkVersions.AndroidApiLevel29;
        PlayerSettings.SetApplicationIdentifier(NamedBuildTarget.Android, "com.gillaredux.stripes.xbox");
        PlayerSettings.productName = "Gilla Redux Xbox";
        EditorUserBuildSettings.buildAppBundle = false;
        GillaXRSetup.Android();
        GillaLightmapSetup.Apply();

        var xr = UnityEngine.XR.OpenXR.OpenXRSettings.GetSettingsForBuildTargetGroup(BuildTargetGroup.Android);
        if (xr == null)
            throw new BuildFailedException("Android OpenXR settings are missing.");
        UnityEditor.XR.Management.XRGeneralSettingsPerBuildTarget perTarget;
        EditorBuildSettings.TryGetConfigObject(UnityEngine.XR.Management.XRGeneralSettings.k_SettingsKey, out perTarget);
        var settings = perTarget != null ? perTarget.SettingsForBuildTarget(BuildTargetGroup.Android) : null;
        if (settings == null || settings.Manager == null ||
            !settings.Manager.activeLoaders.Any(loader => loader != null && loader.GetType().FullName == "UnityEngine.XR.OpenXR.OpenXRLoader"))
            throw new BuildFailedException("Android OpenXR loader is missing.");

        AssetDatabase.SaveAssets();
        Debug.Log("[GillaBuild] Cloud pre-export ready: Android ARM64 IL2CPP, APK, Vulkan/OpenXR, restored lightmaps.");
    }

    [MenuItem("Gilla/Build Quest APK")]
    public static void Apk()
    {
        Directory.CreateDirectory(Path.GetDirectoryName(Output));
        if (EditorUserBuildSettings.activeBuildTarget != BuildTarget.Android)
        {
            Debug.Log("[GillaBuild] switching the project to Android (the first time re-imports assets and takes a while)");
            EditorUserBuildSettings.SwitchActiveBuildTarget(BuildTargetGroup.Android, BuildTarget.Android);
        }
        PlayerSettings.SetScriptingBackend(NamedBuildTarget.Android, ScriptingImplementation.IL2CPP);
        PlayerSettings.Android.targetArchitectures = AndroidArchitecture.ARM64;
        PlayerSettings.Android.minSdkVersion = AndroidSdkVersions.AndroidApiLevel29;
        PlayerSettings.SetApplicationIdentifier(NamedBuildTarget.Android, "com.gillaredux.stripes.xbox");
        PlayerSettings.productName = "Gilla Redux Xbox";
        EditorUserBuildSettings.buildAppBundle = false;
        GillaXRSetup.Android();
        GillaLightmapSetup.Apply();

        var options = new BuildPlayerOptions
        {
            scenes = EditorBuildSettings.scenes.Where(s => s.enabled).Select(s => s.path).ToArray(),
            locationPathName = Output,
            target = BuildTarget.Android,
            targetGroup = BuildTargetGroup.Android,
            options = BuildOptions.None,
        };
        Debug.Log("[GillaBuild] building " + string.Join(", ", options.scenes) + " -> " + Output);
        BuildReport report = BuildPipeline.BuildPlayer(options);
        BuildSummary s = report.summary;
        Debug.Log("[GillaBuild] result=" + s.result + " errors=" + s.totalErrors + " warnings=" + s.totalWarnings
            + " size=" + (s.totalSize / (1024 * 1024)) + "MB time=" + s.totalTime);
        if (s.result != BuildResult.Succeeded)
        {
            foreach (var step in report.steps)
                foreach (var m in step.messages)
                    if (m.type == LogType.Error || m.type == LogType.Exception)
                        Debug.LogError("[GillaBuild] " + step.name + ": " + m.content);
            throw new BuildFailedException("Xbox Android build failed; see Unity log.");
        }
        else
        {
            if (!Application.isBatchMode) EditorUtility.RevealInFinder(Output);
        }
    }
}
