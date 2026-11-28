// HLA (IEEE 1516-2010, "HLA Evolved"): GeoWorld come federato di una
// federazione RPR-FOM.
//
// HLA vuole un RTI di terze parti (Pitch pRTI, MAK RTI, OpenRTI...), con le
// sue intestazioni e le sue librerie. Nessuno deve aver bisogno di un RTI per
// compilare GeoWorld (docs/fase7-design.md, sezione 9): questo modulo si
// compila SEMPRE, ma parla con un RTI solo se lo trova.
//
//   GEOWORLD_HLA_RTI   la cartella dell'RTI: include/ (o include/rti1516e/,
//                      come OpenRTI) con RTI/RTI1516.h, lib/ con le librerie,
//                      bin/ con le DLL (copiate accanto all'eseguibile)
//   GEOWORLD_HLA_LIBS  le librerie da collegare, separate da ';' (di serie
//                      quelle di OpenRTI: rti1516e e fedtime1516e). Pitch:
//                      librti1516e64.lib;libfedtime1516e64.lib
//
// Senza la variabile: WITH_GEOWORLD_HLA=0, il modulo c'e' e geo.Hla.Join dice
// che manca l'RTI. Lo strato puro (la codifica, l'RPR-FOM) sta in GeoEntities
// e si prova senza RTI (Tools/StandaloneTests/geohla_main.cpp).
using System;
using System.IO;
using UnrealBuildTool;

public class GeoHla : ModuleRules
{
	public GeoHla(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "GeoCore", "GeoEntities" });
		// La riga nel riquadro della posizione (UGeoPositionHudSubsystem).
		PrivateDependencyModuleNames.AddRange(new string[] { "GeoRender" });

		string Rti = Environment.GetEnvironmentVariable("GEOWORLD_HLA_RTI");
		string Include = string.IsNullOrEmpty(Rti) ? "" : Path.Combine(Rti, "include");
		if (!string.IsNullOrEmpty(Include) && Directory.Exists(Path.Combine(Include, "rti1516e")))
		{
			Include = Path.Combine(Include, "rti1516e");
		}
		bool bHaveRti = !string.IsNullOrEmpty(Include) && File.Exists(Path.Combine(Include, "RTI", "RTI1516.h"));
		PublicDefinitions.Add("WITH_GEOWORLD_HLA=" + (bHaveRti ? "1" : "0"));
		if (!bHaveRti)
		{
			if (!string.IsNullOrEmpty(Rti))
			{
				Console.WriteLine("GeoHla: GEOWORLD_HLA_RTI=" + Rti + " ma non trovo include/RTI/RTI1516.h: HLA spento");
			}
			return;
		}

		PrivateIncludePaths.Add(Include);
		// Le intestazioni dell'RTI lanciano eccezioni (RTI::Exception): il modulo le deve gestire.
		bEnableExceptions = true;
		string LibDir = Path.Combine(Rti, "lib");
		string Libs = Environment.GetEnvironmentVariable("GEOWORLD_HLA_LIBS");
		if (string.IsNullOrEmpty(Libs))
		{
			Libs = Target.Platform == UnrealTargetPlatform.Win64 ? "rti1516e.lib;fedtime1516e.lib" : "librti1516e.so;libfedtime1516e.so";
		}
		foreach (string Lib in Libs.Split(';'))
		{
			string Name = Lib.Trim();
			if (Name.Length == 0) { continue; }
			PublicAdditionalLibraries.Add(Path.IsPathRooted(Name) ? Name : Path.Combine(LibDir, Name));
		}
		string Bin = Path.Combine(Rti, "bin");
		if (Target.Platform == UnrealTargetPlatform.Win64 && Directory.Exists(Bin))
		{
			foreach (string Dll in Directory.GetFiles(Bin, "*.dll"))
			{
				RuntimeDependencies.Add("$(BinaryOutputDir)/" + Path.GetFileName(Dll), Dll);
			}
		}
	}
}
