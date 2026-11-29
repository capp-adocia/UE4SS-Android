// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

using System.IO;
using UnrealBuildTool;

public class UE4SSAndroid : ModuleRules
{
    public UE4SSAndroid(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.Add("Core");
        PrivateDependencyModuleNames.AddRange(new[] { "CoreUObject", "Engine" });

        if (Target.Platform == UnrealTargetPlatform.Android)
        {
            string RuntimeDirectory = Path.Combine(PluginDirectory, "ThirdParty", "Runtime");
            string RuntimeLibrary = Path.Combine(RuntimeDirectory, "lib", "arm64-v8a", "libue4ss_android.so");
            if (!File.Exists(RuntimeLibrary))
            {
                throw new BuildException("Missing {0}. Run integration/install-uetest.sh first.", RuntimeLibrary);
            }

            PrivateIncludePaths.Add(Path.Combine(RuntimeDirectory, "include"));
            PublicSystemLibraries.AddRange(new[] { "log", "dl" });
            AdditionalPropertiesForReceipt.Add("AndroidPlugin", Path.Combine(PluginDirectory, "UE4SSAndroid_UPL.xml"));
            RuntimeDependencies.Add(Path.Combine(PluginDirectory, "Mods", "HealthCheck", "Scripts", "main.lua"),
                StagedFileType.UFS);
        }
    }
}
