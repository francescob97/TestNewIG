// =============================================================================
//  geomodel_info -- Che cosa c'e' dentro un modello, senza Unreal.
//
//      geomodel_info D:\db\Models\carro\carro.flt [cartella dei modelli]
//      geomodel_info D:\modelli\radar.glb
//
//  Lo legge con gli stessi lettori del motore (Models/*.h) e stampa: il
//  formato, gli avvisi, l'albero dei nodi (con i DOF e i loro limiti, gli
//  switch e le loro maschere, i LOD e le loro distanze), i materiali (con i
//  codici IR di OpenFlight), le texture (trovate o no), e il rig: le parti, i
//  triangoli, le misure in metri negli assi dell'attore. E' il primo controllo
//  da fare su un modello del proprio database prima di provarlo in Unreal.
//
//  Il secondo argomento (facoltativo) e' la cartella dove cercare le texture
//  per nome, come fa geo.Entities.ModelFolder.
//
//  Il DESCRITTORE (docs/modelli-design.md, sezione 14): quello accanto al
//  modello (carro.flt -> carro.geoworld.json) o, se manca, quello automatico
//  dai nomi delle parti. Si stampa che cosa risponde a DIS e CIGI, le regole,
//  le curve, i punti di attacco, i cavi, e gli avvisi (una parte che non c'e').
//  Il rig si fa come in Unreal: con le parti che il descrittore nomina.
// =============================================================================
#include "Models/ModelDescriptor.h"
#include "Models/ModelLoader.h"
#include "Models/ModelRig.h"
#include "Models/RigDrive.h"
#include "Models/Thermal.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

using namespace GeoWorld::Models;

static void PrintNode(const FModel& Model, int32_t Index, int Depth)
{
	const FModelNode& N = Model.Nodes[static_cast<size_t>(Index)];
	size_t Triangles = 0;
	for (const int32_t Mesh : N.Meshes) { Triangles += Model.Meshes[static_cast<size_t>(Mesh)].TriangleCount(); }
	std::printf("%*s%s '%s'", Depth * 2, "", NodeKindName(N.Kind), N.Name.c_str());
	if (Triangles > 0) { std::printf(", %zu triangoli", Triangles); }
	if (N.bHasMatrix) { std::printf(", matrice (spostamento %.2f %.2f %.2f m)", N.Local.T[0], N.Local.T[1], N.Local.T[2]); }
	if (N.Kind == ENodeKind::Dof)
	{
		const FDof& D = N.Dof;
		std::printf(", origine %.3f %.3f %.3f m", D.Frame.T[0], D.Frame.T[1], D.Frame.T[2]);
		static const char* Names[3] = { "beccheggio", "rollio", "imbardata" };
		for (int I = 0; I < 3; ++I)
		{
			if (D.Rotate[I].Max > D.Rotate[I].Min) { std::printf(", %s %.0f..%.0f", Names[I], D.Rotate[I].Min, D.Rotate[I].Max); }
			if (D.Translate[I].Max > D.Translate[I].Min) { std::printf(", %c %.2f..%.2f m", "xyz"[I], D.Translate[I].Min, D.Translate[I].Max); }
		}
	}
	if (N.Kind == ENodeKind::Lod) { std::printf(", visibile da %.0f a %.0f m", N.SwitchOut, N.SwitchIn); }
	if (N.Kind == ENodeKind::Switch) { std::printf(", %d maschere, accesa la %d", N.MaskCount(), N.CurrentMask); }
	if (N.Kind == ENodeKind::Sequence) { std::printf(", %zu fotogrammi in %.2f s", N.Children.size(), N.LoopDuration); }
	if (N.Kind == ENodeKind::ExternalRef) { std::printf(", '%s'", N.ExternalPath.c_str()); }
	if (N.bAnimated) { std::printf(", ANIMATO"); }
	std::printf("\n");
	if (Depth > 40) { return; }
	for (const int32_t Child : N.Children) { PrintNode(Model, Child, Depth + 1); }
}

static std::string PartNameAt(const FModelRig& Rig, const std::vector<int32_t>& Parts, size_t Index)
{
	const int32_t Part = Index < Parts.size() ? Parts[Index] : -1;
	return Part >= 0 && static_cast<size_t>(Part) < Rig.Parts.size() ? "'" + Rig.Parts[static_cast<size_t>(Part)].Name + "'" : std::string("(MANCA)");
}

static void PrintDescriptor(const FModelRig& Rig, const FBoundDescriptor& Bound, const std::string& Source)
{
	const FModelDescriptor& D = Bound.Desc;
	std::printf("\nIl descrittore: %s\n", Source.c_str());
	if (D.IsEmpty()) { std::printf("  vuoto: niente si muove da solo, e i protocolli non hanno parti a cui arrivare\n"); }
	for (size_t I = 0; I < D.Articulations.size(); ++I)
	{
		const FDescArticulation& A = D.Articulations[I];
		if (A.Source == EArticulationSource::Name) { std::printf("  articolazione '%s'", A.Name.c_str()); }
		else
		{
			const char* ClassName = A.Source == EArticulationSource::Dis ? DisPartClassName(A.Id) : "";
			std::printf("  articolazione %s %u%s%s%s", ArticulationSourceName(A.Source), A.Id, *ClassName ? " (" : "", ClassName, *ClassName ? ")" : "");
		}
		std::printf(" -> parte %s, %s", PartNameAt(Rig, Bound.ArticulationPart, I).c_str(), A.bAnyMotion ? "gli assi che arrivano" : MotionName(A.Motion));
		if (A.Sign < 0.0) { std::printf(", segno -"); }
		if (A.Scale != 1.0) { std::printf(", scala %.3g", A.Scale); }
		if (A.Offset != 0.0) { std::printf(", piu' %.3g", A.Offset); }
		if (A.bLimits) { std::printf(", da %.1f a %.1f", A.Min, A.Max); }
		if (A.bPivot) { std::printf(", perno %.2f %.2f %.2f m", A.Pivot[0], A.Pivot[1], A.Pivot[2]); }
		std::printf("\n");
	}
	for (size_t I = 0; I < D.Procedural.size(); ++I)
	{
		const FDescProcedural& P = D.Procedural[I];
		const char* When = P.When == EProceduralWhen::Engine ? "con il motore acceso" : P.When == EProceduralWhen::Moving ? "quando si muove" : "sempre";
		std::printf("  regola su %s: ", PartNameAt(Rig, Bound.ProceduralPart, I).c_str());
		if (P.Type == EProceduralType::Rotor) { std::printf("rotore, %.0f giri/min", P.Rpm); }
		else if (P.Type == EProceduralType::Wheel) { std::printf("ruota, raggio %.2f m", P.Radius); }
		else { std::printf("sterzo, passo %.2f m, al piu' %.0f gradi", P.Wheelbase, P.MaxAngle); }
		std::printf(", %s, %s\n", MotionName(P.Motion), When);
	}
	for (size_t I = 0; I < D.Curves.size(); ++I)
	{
		const FDescCurve& C = D.Curves[I];
		std::printf("  curva '%s' su %s: %s, %zu chiavi, %.2f s\n", C.Name.c_str(), PartNameAt(Rig, Bound.CurvePart, I).c_str(), MotionName(C.Motion),
			C.Curve.Keys.size(), C.Curve.Duration());
	}
	for (size_t I = 0; I < D.Sequences.size(); ++I)
	{
		const FDescSequence& S = D.Sequences[I];
		std::printf("  sequenza '%s': %s%s\n", S.Name.c_str(), S.bEnabled ? "accesa" : "spenta",
			I < Bound.SequenceSwitch.size() && Bound.SequenceSwitch[I] >= 0 ? "" : " (NON C'E' nel modello)");
	}
	for (size_t I = 0; I < D.AttachPoints.size(); ++I)
	{
		const FDescAttachPoint& A = D.AttachPoints[I];
		std::printf("  attacco '%s': stazione %u, parte %s, %.2f %.2f %.2f m\n", A.Name.c_str(), A.Station, PartNameAt(Rig, Bound.AttachPart, I).c_str(),
			A.Position[0], A.Position[1], A.Position[2]);
	}
	for (size_t I = 0; I < D.Cables.size(); ++I)
	{
		const FDescCable& C = D.Cables[I];
		std::printf("  cavo '%s': da '%s' a '%s', lungo %.2f m, %d segmenti, raggio %.3f m\n", C.Name.c_str(), C.From.Part.c_str(), C.To.Part.c_str(),
			I < Bound.CableLength.size() ? Bound.CableLength[I] : 0.0, C.Segments, C.Radius);
	}
	for (const std::string& Warning : Bound.Warnings) { std::printf("  AVVISO: %s\n", Warning.c_str()); }
}

static void PrintThermal(const FModelRig& Rig, const FThermalModel* Thermal)
{
	if (!Thermal)
	{
		std::printf("\nLa termica: nessuna sezione 'thermal' nel descrittore: zone di serie del dominio dell'entita' (geo.Entities.Thermal)\n");
		return;
	}
	std::printf("\nLa termica (dal descrittore):\n");
	const std::vector<int32_t> Zones = PartZones(Rig, *Thermal);
	for (size_t Z = 0; Z < Thermal->Zones.size(); ++Z)
	{
		const FThermalZone& Zone = Thermal->Zones[Z];
		std::printf("  zona '%s': %.3g J/K, %.2f m2, emissivita' %.2f, assorbimento %.2f", Zone.Name.c_str(), Zone.Capacity, Zone.Area, Zone.Emissivity, Zone.Absorptance);
		if (Zone.Power > 0.0) { std::printf(", %.0f W", Zone.Power); }
		if (Zone.MaxK > 0.0) { std::printf(", al piu' %.0f C", Zone.MaxK - ThermalConstants::ZeroCelsiusK); }
		if (Zone.FixedK > 0.0) { std::printf(", fissa a %.0f C", Zone.FixedK - ThermalConstants::ZeroCelsiusK); }
		std::string Parts;
		for (size_t P = 0; P < Zones.size(); ++P) { if (Zones[P] == static_cast<int32_t>(Z)) { Parts += (Parts.empty() ? "" : ", ") + Rig.Parts[P].Name; } }
		std::printf("; parti: %s\n", Parts.empty() ? "(nessuna)" : Parts.c_str());
	}
	for (const std::string& Warning : Thermal->Warnings) { std::printf("  AVVISO: %s\n", Warning.c_str()); }
}

int main(int ArgCount, char** Arguments)
{
	if (ArgCount < 2)
	{
		std::printf("uso: geomodel_info <modello.flt|.obj|.gltf|.glb> [cartella dei modelli]\n");
		return 2;
	}
	namespace fs = std::filesystem;
	FFileAccess Files;
	Files.Read = [](const std::string& Path, std::vector<uint8_t>& Out)
	{
		std::ifstream In(fs::u8path(Path), std::ios::binary);
		if (!In) { return false; }
		Out.assign(std::istreambuf_iterator<char>(In), std::istreambuf_iterator<char>());
		return true;
	};
	Files.Exists = [](const std::string& Path)
	{
		std::error_code Error;
		return fs::is_regular_file(fs::u8path(Path), Error);
	};

	std::unordered_map<std::string, std::string> Index;
	if (ArgCount >= 3)
	{
		std::error_code Error;
		for (fs::recursive_directory_iterator It(fs::u8path(Arguments[2]), Error), End; !Error && It != End; It.increment(Error))
		{
			if (It->is_regular_file(Error)) { Index.emplace(LowerCase(It->path().filename().u8string()), NormalisePath(It->path().u8string())); }
		}
		std::printf("cartella dei modelli: %zu file\n", Index.size());
	}
	FLoadOptions Options;
	Options.TextureIndex = Index.empty() ? nullptr : &Index;

	FModel Model;
	std::string Error;
	const std::string Path = NormalisePath(Arguments[1]);
	if (!LoadModelFile(Path, Files, Model, Error, Options))
	{
		std::printf("ERRORE: %s\n", Error.c_str());
		return 1;
	}
	std::printf("%s: %s, %zu nodi, %zu triangoli, %zu materiali, %zu texture, %zu punti luce\n", Path.c_str(), Model.Format.c_str(),
		Model.Nodes.size(), Model.TriangleCount(), Model.Materials.size(), Model.Textures.size(), Model.LightPoints.size());
	for (const std::string& Warning : Model.Warnings) { std::printf("  avviso: %s\n", Warning.c_str()); }

	std::printf("\nI nodi:\n");
	PrintNode(Model, 0, 1);

	std::printf("\nLe texture:\n");
	for (const FModelTexture& T : Model.Textures)
	{
		if (!T.Embedded.empty()) { std::printf("  %-50s dentro il file (%s, %zu byte)\n", T.Path.c_str(), T.MimeType.empty() ? "?" : T.MimeType.c_str(), T.Embedded.size()); }
		else { std::printf("  %-50s %s\n", T.Path.c_str(), T.Resolved.empty() ? "NON TROVATA" : T.Resolved.c_str()); }
	}
	std::printf("\nI materiali:\n");
	for (size_t I = 0; I < Model.Materials.size(); ++I)
	{
		const FModelMaterial& M = Model.Materials[I];
		std::printf("  %2zu  '%s', texture %d%s%s", I, M.Name.c_str(), M.Texture, M.bTwoSided ? ", due lati" : "", M.bTranslucent ? ", trasparente" : "");
		if (M.AlphaMode == EAlphaMode::Mask) { std::printf(", ritagliato sotto %.2f", M.AlphaCutoff); }
		if (M.AlphaMode == EAlphaMode::Opaque) { std::printf(", opaco (alfa ignorato)"); }
		if (M.Metallic >= 0.0f) { std::printf(", metallo %.2f", M.Metallic); }
		if (M.Roughness >= 0.0f) { std::printf(", rugosita' %.2f", M.Roughness); }
		if (M.Emissive[0] + M.Emissive[1] + M.Emissive[2] > 0.0f) { std::printf(", luce propria %.2f %.2f %.2f", M.Emissive[0], M.Emissive[1], M.Emissive[2]); }
		if (M.IrMaterial >= 0) { std::printf(", materiale IR %d", M.IrMaterial); }
		if (M.SurfaceCode >= 0) { std::printf(", codice di superficie %d", M.SurfaceCode); }
		std::printf("\n");
	}

	// Il descrittore, come lo cerca la libreria dei modelli: accanto al modello, o automatico.
	FModelDescriptor Descriptor;
	std::string DescriptorSource = "automatico (dai nomi delle parti: un aiuto, non una garanzia)";
	{
		const std::string Beside = DescriptorPathBeside(Path);
		std::vector<uint8_t> Text;
		const std::function<bool(const std::string&, std::vector<uint8_t>&)> ReadFile = Files.Read;
		bool bRead = false;
		if (ReadFile(Beside, Text))
		{
			std::string DescriptorError;
			if (ParseModelDescriptor(std::string(Text.begin(), Text.end()), Descriptor, DescriptorError)) { DescriptorSource = Beside; bRead = true; }
			else { std::printf("  ERRORE nel descrittore %s: %s (si usa quello automatico)\n", Beside.c_str(), DescriptorError.c_str()); }
		}
		if (!bRead) { Descriptor = AutoDescriptor(Model); }
	}
	FThermalModel Thermal;
	const bool bThermal = ParseThermalSection(Descriptor.Raw["thermal"], Thermal);
	FRigOptions RigOptions;
	RigOptions.KeepNodes = Descriptor.NamedParts();
	for (const std::string& Name : ThermalKeepNodes(Model, bThermal ? &Thermal : nullptr)) { RigOptions.KeepNodes.push_back(Name); }
	FModelRig Rig = BuildRig(Model, RigOptions);
	const FBoundDescriptor Bound = BindDescriptor(Descriptor, Rig);
	std::printf("\nIl rig (assi dell'attore: X avanti, Y destra, Z alto; metri):\n");
	std::printf("  %zu parti, %zu DOF, %zu animate, %zu switch/sequenze, %zu triangoli\n", Rig.Parts.size(), Rig.DofCount(), Rig.AnimatedCount(),
		Rig.Switches.size(), Rig.TriangleCount());
	std::printf("  misure: avanti %.2f..%.2f, destra %.2f..%.2f, alto %.2f..%.2f (lungo %.2f m)\n", Rig.BoundsMin[0], Rig.BoundsMax[0],
		Rig.BoundsMin[1], Rig.BoundsMax[1], Rig.BoundsMin[2], Rig.BoundsMax[2], Rig.Extent());
	// I triangoli girati: (B - A) x (C - A) contro la normale dei vertici. Se sono tanti, il
	// modello si vedra' "da dentro" (o il file ha le normali sbagliate).
	size_t Against = 0, Counted = 0;
	for (const FRigPart& P : Rig.Parts)
	{
		for (const FRigSection& S : P.Sections)
		{
			for (size_t T = 0; T + 2 < S.Indices.size(); T += 3)
			{
				const FRigVertex& A = S.Vertices[S.Indices[T]];
				const FRigVertex& B = S.Vertices[S.Indices[T + 1]];
				const FRigVertex& C = S.Vertices[S.Indices[T + 2]];
				const double U[3] = { B.P[0] - A.P[0], B.P[1] - A.P[1], B.P[2] - A.P[2] };
				const double V[3] = { C.P[0] - A.P[0], C.P[1] - A.P[1], C.P[2] - A.P[2] };
				const double X[3] = { U[1] * V[2] - U[2] * V[1], U[2] * V[0] - U[0] * V[2], U[0] * V[1] - U[1] * V[0] };
				const double N[3] = { A.N[0] + B.N[0] + C.N[0], A.N[1] + B.N[1] + C.N[1], A.N[2] + B.N[2] + C.N[2] };
				const double Dot = X[0] * N[0] + X[1] * N[1] + X[2] * N[2];
				if (X[0] == 0.0 && X[1] == 0.0 && X[2] == 0.0) { continue; }
				++Counted;
				if (Dot < 0.0) { ++Against; }
			}
		}
	}
	std::printf("  triangoli girati contro le loro normali: %zu su %zu%s\n", Against, Counted,
		Counted > 0 && Against * 10 > Counted ? "  <-- TANTI: il modello si vedra' da dentro, o le normali del file sono sbagliate" : "");
	for (size_t I = 0; I < Rig.Parts.size(); ++I)
	{
		const FRigPart& P = Rig.Parts[I];
		std::printf("  [%zu] %s%s, %zu triangoli in %zu sezioni", I, P.Kind == EPartKind::Dof ? "DOF " : P.Kind == EPartKind::Animated ? "animata " : "",
			P.Name.c_str(), P.TriangleCount(), P.Sections.size());
		if (P.Parent >= 0) { std::printf(", dentro [%d]", P.Parent); }
		if (!P.Switches.empty()) { std::printf(", se lo switch %d mostra il figlio %d", P.Switches.back().Switch, P.Switches.back().Child); }
		if (!P.Lods.empty()) { std::printf(", da %.0f a %.0f m", P.Lods.back().Near, P.Lods.back().Far); }
		if (P.bArticulated) { std::printf(", ARTICOLATA (perno %.2f %.2f %.2f m, nel sistema della parte)", P.Pivot[0], P.Pivot[1], P.Pivot[2]); }
		if (P.bHasBounds)
		{
			// Il contenitore nel sistema della radice, a riposo: le coordinate da scrivere nel descrittore (perni, attacchi).
			const FAffine ToRoot = PartToRoot(Rig, DefaultRigState(Rig), static_cast<int32_t>(I));
			double Low[3] = { 1e300, 1e300, 1e300 }, High[3] = { -1e300, -1e300, -1e300 };
			for (int Corner = 0; Corner < 8; ++Corner)
			{
				const double Local[3] = { (Corner & 1) ? P.BoundsMax[0] : P.BoundsMin[0], (Corner & 2) ? P.BoundsMax[1] : P.BoundsMin[1], (Corner & 4) ? P.BoundsMax[2] : P.BoundsMin[2] };
				double Root[3];
				ToRoot.ApplyPoint(Local, Root);
				for (int K = 0; K < 3; ++K) { Low[K] = std::min(Low[K], Root[K]); High[K] = std::max(High[K], Root[K]); }
			}
			std::printf("\n        nella radice: avanti %.2f..%.2f, destra %.2f..%.2f, alto %.2f..%.2f", Low[0], High[0], Low[1], High[1], Low[2], High[2]);
		}
		std::printf("\n");
	}
	if (!Rig.Animations.empty())
	{
		std::printf("\nLe animazioni (geo.Entities.Animation, o 'anim' nella regola):\n");
		for (size_t I = 0; I < Rig.Animations.size(); ++I)
		{
			const FRigAnimation& A = Rig.Animations[I];
			std::printf("  %zu  '%s': %.2f s, %zu canali\n", I, A.Name.c_str(), A.Duration, A.Channels.size());
		}
	}
	PrintDescriptor(Rig, Bound, DescriptorSource);
	PrintThermal(Rig, bThermal ? &Thermal : nullptr);
	return 0;
}
