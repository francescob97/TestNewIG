#include "GeoEntitySubsystem.h"

#include "GeoCoreModule.h"
#include "GeoEntitySettings.h"
#include "GeoPositionHudSubsystem.h"
#include "Geo/Ellipsoid.h"
#include "Geo/GeoUnits.h"
#include "Georeference/GeoPlaces.h"
#include "Georeference/GeoreferenceSubsystem.h"
#include "Entities/EntityFrames.h"
#include "Entities/SharedMemoryFormat.h"
#include "Entities/TerrainQuery.h"
#include "ModelLibrary/GeoModelLibrary.h"
#include "Models/Articulation.h"
#include "Models/Collision.h"
#include "Models/Damage.h"
#include "Models/Effects.h"
#include "Models/ModelDescriptor.h"
#include "Models/ModelLoader.h"
#include "Models/RigDrive.h"
#include "Models/Thermal.h"
#include "Models/Visibility.h"
#include "Sources/GeoSharedMemorySource.h"
#include "Sky/GeoSkySubsystem.h"
#include "Water/GeoWaterSubsystem.h"
#include "Weather/GeoWeatherSubsystem.h"

#include "CanvasItem.h"
#include "Components/SceneComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Debug/DebugDrawService.h"
#include "DrawDebugHelpers.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/GameViewportClient.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "SceneInterface.h"
#include "SceneView.h"
#include "UnrealClient.h"
#include "UObject/Package.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

using namespace GeoWorld;
using namespace GeoWorld::Entities;

namespace
{
	const TCHAR* EntityCubePath = TEXT("/Engine/BasicShapes/Cube.Cube");
	const TCHAR* EntityMaterialPath = TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");
	const TCHAR* EntityCylinderPath = TEXT("/Engine/BasicShapes/Cylinder.Cylinder");
	/** I falsi colori: il materiale dei modelli (con la luce propria); se manca, quello delle scatole. */
	const TCHAR* EntityThermalMaterialPath = TEXT("/GeoWorld/Materials/M_GeoEntity.M_GeoEntity");
	/** Gli sbuffi del danno: sfere del motore con il materiale degli effetti (o, se manca, quello delle scatole). */
	const TCHAR* EntitySphereMeshPath = TEXT("/Engine/BasicShapes/Sphere.Sphere");
	const TCHAR* EntityEffectMaterialPath = TEXT("/GeoWorld/Materials/M_GeoEffect.M_GeoEffect");
	/** Quanti sbuffi per emettitore (fumo, fuoco), quanti detriti al piu' e quanto restano (s). */
	constexpr int32 EntitySmokePuffs = 24;
	constexpr int32 EntityFirePuffs = 16;
	constexpr int32 EntityMaxDebris = 64;
	constexpr double EntityDebrisLifeS = 300.0;
	/** Quanti joule per chilo portano una parte da integra a distrutta (se il descrittore non lo dice). */
	constexpr double EntityToughnessPerKg = 50.0;
	/** Ogni quanto si fa un passo della termica, s (la temperatura cambia in minuti, non in frame). */
	constexpr double EntityThermalPeriodS = 1.0;

	/** Ogni quanto si tolgono quelle che tacciono, e si sceglie chi ha un attore, s. */
	constexpr double EntityExpirePeriodS = 0.5;
	constexpr double EntitySelectPeriodS = 0.25;
	/** Chi ha gia' un attore lo tiene fino a un po' oltre il raggio (niente sfarfallio al bordo). */
	constexpr double EntityRadiusHysteresis = 1.05;
	/** Il nome si scrive un po' sopra l'entita' (in multipli della sua grandezza), e fin dove, m. */
	constexpr double EntityLabelAbove = 0.7;
	constexpr double EntityLabelMaxDistanceM = 50000.0;
	/** La camera che segue: dietro e sopra, in multipli della grandezza dell'entita' piu' un minimo, m. */
	constexpr double EntityFollowBack = 3.0;
	constexpr double EntityFollowBackMinM = 25.0;
	constexpr double EntityFollowUp = 0.8;
	constexpr double EntityFollowUpMinM = 6.0;

	/** I colori delle fazioni: altro giallo, amico blu, avversario rosso, neutrale verde; il ripiego magenta. */
	const FLinearColor EntityForceColours[5] = {
		FLinearColor(0.9f, 0.75f, 0.1f), FLinearColor(0.15f, 0.35f, 0.95f), FLinearColor(0.9f, 0.12f, 0.1f),
		FLinearColor(0.15f, 0.7f, 0.2f), FLinearColor(0.85f, 0.1f, 0.85f) };

	FString ToFString(const std::string& Text) { return FString(UTF8_TO_TCHAR(Text.c_str())); }

	FVector ToVector(const Core::FEcef& V) { return FVector(V.X, V.Y, V.Z); }

	/** Il nome di un'entita' per i messaggi: il nominativo, o il numero. */
	FString EntityRecordLabel(const FEntityRecord& Record)
	{
		return Record.Label.empty() ? FString::Printf(TEXT("#%llu"), Record.Key.Native) : ToFString(Record.Label);
	}

	/** Le forme di collisione di scatole (centro e misure nell'attore, metri). */
	TSharedPtr<const GeoWorld::Models::FCollisionModel, ESPMode::ThreadSafe> EntityBoxCollision(const std::vector<std::array<double, 6>>& Boxes)
	{
		return MakeShared<const GeoWorld::Models::FCollisionModel, ESPMode::ThreadSafe>(GeoWorld::Models::BoxCollisionShapes(Boxes));
	}

	/** Una chiave per le coppie che si toccano (il terreno e' l'ultima). */
	uint64 EntityContactId(const FEntityKey& Key) { return (static_cast<uint64>(Key.Source) << 56) ^ Key.Native; }
	constexpr uint64 EntityTerrainContactId = ~0ull;

	/**
	 * Da una trasformazione del rig (colonne = immagini degli assi) a una
	 * FTransform. NOTA UE: FMatrix e' "a vettore riga": le righe sono le
	 * immagini degli assi e l'ultima la traslazione.
	 */
	FTransform AffineToTransform(const GeoWorld::Models::FAffine& A)
	{
		FMatrix M = FMatrix::Identity;
		for (int32 Row = 0; Row < 3; ++Row)
		{
			for (int32 Column = 0; Column < 3; ++Column) { M.M[Row][Column] = A.M[Column][Row]; }
			M.M[3][Row] = A.T[Row];
		}
		return FTransform(M);
	}

	/** Il descrittore agganciato di un modello; uno vuoto se non ne ha (Models/RigDrive.h). */
	const GeoWorld::Models::FBoundDescriptor& EntityDescriptorOf(const FGeoLoadedModel& Model)
	{
		static const GeoWorld::Models::FBoundDescriptor EntityEmptyDescriptor;
		return Model.Descriptor.IsValid() ? *Model.Descriptor : EntityEmptyDescriptor;
	}

	/** "1.2.225.1.3" (i campi che mancano sono 0) -> un tipo di entita'. False se non si legge. */
	bool EntityParseKind(const FString& Text, FEntityKind& Out)
	{
		TArray<FString> Fields;
		Text.ParseIntoArray(Fields, TEXT("."), false);
		if (Fields.Num() < 1 || Fields.Num() > 7) { return false; }
		int32 Values[7] = { 0, 0, 0, 0, 0, 0, 0 };
		for (int32 Index = 0; Index < Fields.Num(); ++Index)
		{
			const FString Field = Fields[Index].TrimStartAndEnd();
			if (!Field.IsNumeric() || Field.Contains(TEXT("-")) || Field.Contains(TEXT("."))) { return false; }
			Values[Index] = FCString::Atoi(*Field);
			if (Values[Index] > (Index == 2 ? 65535 : 255)) { return false; }
		}
		Out.Kind = static_cast<uint8>(Values[0]);
		Out.Domain = static_cast<uint8>(Values[1]);
		Out.Country = static_cast<uint16>(Values[2]);
		Out.Category = static_cast<uint8>(Values[3]);
		Out.Subcategory = static_cast<uint8>(Values[4]);
		Out.Specific = static_cast<uint8>(Values[5]);
		Out.Extra = static_cast<uint8>(Values[6]);
		return true;
	}

	/** Le voci di "motion" nell'ordine dei valori dei comandi: imbardata, beccheggio, rollio, x, y, z. */
	GeoWorld::Models::EMotion EntityMotionAt(int32 Index)
	{
		return static_cast<GeoWorld::Models::EMotion>(FMath::Clamp(Index, 0, GeoWorld::Models::MotionCount - 1));
	}

	/** La forma di serie del dominio (mentre il modello da file si legge, o se non si legge). */
	std::vector<FBoxPart> DefaultShape(const FEntityKind& Kind)
	{
		static const FModelTable BuiltIns;
		const FModelMatch Match = BuiltIns.Find(Kind);
		return Match.Rule ? Match.Rule->Model.Parts : Shapes::Box(3.0, 3.0, 3.0);
	}

	/**
	 * Una vista attaccata a un'entita': lo scostamento negli assi del corpo
	 * (avanti, destra, GIU') passa in quelli dell'attore (avanti, destra,
	 * ALTO: z cambia segno); imbardata a destra, beccheggio in su, rollio a
	 * destra hanno in Unreal gli stessi segni.
	 */
	void EntityViewPose(const FVector& EntityLocation, const FQuat& EntityRotation, const FVector& OffsetBodyM, const FRotator& RelativeDeg,
		FVector& OutLocation, FQuat& OutRotation)
	{
		const FVector OffsetActor(OffsetBodyM.X, OffsetBodyM.Y, -OffsetBodyM.Z);
		OutLocation = EntityLocation + EntityRotation.RotateVector(OffsetActor * Units::MetersToUu);
		OutRotation = EntityRotation * RelativeDeg.Quaternion();
	}
}

// ============================================================================
//  Vita
// ============================================================================

bool UGeoEntitySubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer)) { return false; }
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game
	              || World->WorldType == EWorldType::PIE
	              || World->WorldType == EWorldType::Editor);
}

void UGeoEntitySubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Collection.InitializeDependency<UGeoreferenceSubsystem>();
	Queue = MakeShared<FGeoEntityQueue, ESPMode::ThreadSafe>();

	const UGeoEntitySettings* Settings = GetDefault<UGeoEntitySettings>();
	Registry.Settings.BlendSeconds = Settings->BlendSeconds;
	TimeoutSeconds = Settings->TimeoutSeconds;
	ActorRadiusM = Settings->ActorRadiusM;
	MaxActors = Settings->MaxActors;
	bLabels = Settings->bLabels;
	Registry.GeoidUndulation = [this](const Core::FGeodetic& Where) { return UndulationAt(Where); };
	Library = MakeShared<FGeoModelLibrary>();
	Library->SetFolder(Settings->ModelFolder.Path);

	if (!Settings->ModelTable.FilePath.IsEmpty())
	{
		TArray<FString> Errors;
		LoadModelTable(Settings->ModelTable.FilePath, Errors);
		for (const FString& Error : Errors) { UE_LOG(LogGeoWorld, Warning, TEXT("[GeoWorld] Modelli delle entita': %s"), *Error); }
	}

	// I nomi: il motore chiama DrawLabels per ogni viewport, a ogni frame.
	GameDrawHandle = UDebugDrawService::Register(TEXT("Game"), FDebugDrawDelegate::CreateUObject(this, &UGeoEntitySubsystem::DrawLabels));
	EditorDrawHandle = UDebugDrawService::Register(TEXT("Editor"), FDebugDrawDelegate::CreateUObject(this, &UGeoEntitySubsystem::DrawLabels));

	const UWorld* World = GetWorld();
	if (Settings->bListenOnStart && World && World->IsGameWorld())
	{
		FString Error;
		if (!ListenSharedMemory(Settings->SharedMemoryName, Error))
		{
			UE_LOG(LogGeoWorld, Warning, TEXT("[GeoWorld] Entita': %s"), *Error);
		}
	}
}

void UGeoEntitySubsystem::Deinitialize()
{
	// La funzione registrata punta a "this": va tolta prima che l'oggetto sparisca.
	UDebugDrawService::Unregister(GameDrawHandle);
	UDebugDrawService::Unregister(EditorDrawHandle);
	// Prima i thread (non devono piu' toccare la coda), poi gli attori.
	for (TUniquePtr<IGeoEntitySource>& Source : Sources) { Source->Close(); }
	Sources.Empty();
	DestroyAllVisuals();
	Library.Reset();
	Registry.Clear();
	Registry.GeoidUndulation = nullptr;
	Queue.Reset();
	CubeMesh.Reset();
	BaseMaterial.Reset();
	for (TStrongObjectPtr<UMaterialInstanceDynamic>& Material : ForceMaterials) { Material.Reset(); }
	AssetMeshes.Empty();
	CylinderMesh.Reset();
	ThermalMaterial.Reset();
	DestroyAllDebris();
	SphereMesh.Reset();
	EffectMaterial.Reset();
	ThermalTracks.Empty();
	DefaultThermalModels.Empty();
	Super::Deinitialize();
}

TStatId UGeoEntitySubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UGeoEntitySubsystem, STATGROUP_Tickables);
}

// ============================================================================
//  Sorgenti
// ============================================================================

bool UGeoEntitySubsystem::ListenSharedMemory(const FString& MemoryName, FString& OutError)
{
	const FString Name = MemoryName.IsEmpty() ? FString(UTF8_TO_TCHAR(GeoWorld::Entities::SharedMemory::Name)) : MemoryName;
	for (const TUniquePtr<IGeoEntitySource>& Source : Sources)
	{
		if (Source->GetAddress() == Name) { return true; }
	}
	TUniquePtr<FGeoSharedMemorySource> Source = MakeUnique<FGeoSharedMemorySource>(NextSourceId++, Name);
	if (!Source->Open(Queue.ToSharedRef(), OutError)) { return false; }
	Sources.Add(MoveTemp(Source));
	return true;
}

void UGeoEntitySubsystem::StopAll()
{
	for (TUniquePtr<IGeoEntitySource>& Source : Sources) { Source->Close(); }
	Sources.Empty();
	// Quello che era gia' in coda non serve piu'.
	FEntityUpdate Discard;
	while (Queue.IsValid() && Queue->Dequeue(Discard)) {}
	DestroyAllVisuals();
	Registry.Clear();
	Distances.Empty();
	ThermalTracks.Empty();
	CommandedEngine.Empty();
	CommandedStores.Empty();
	WorldShapes.Empty();
	ContactTracker.Clear();
	DamageStates.Empty();
	DebrisSpawned.Empty();
	DestroyAllDebris();
	bFollowing = false;
	DetachCamera();
}

bool UGeoEntitySubsystem::AddSource(TUniquePtr<IGeoEntitySource> Source, FString& OutError)
{
	if (!Source.IsValid()) { OutError = TEXT("nessuna sorgente"); return false; }
	for (const TUniquePtr<IGeoEntitySource>& Existing : Sources)
	{
		if (Existing->GetAddress() == Source->GetAddress())
		{
			OutError = FString::Printf(TEXT("%s: c'e' gia'"), *Source->GetName());
			return false;
		}
	}
	if (!Source->Open(Queue.ToSharedRef(), OutError)) { return false; }
	Sources.Add(MoveTemp(Source));
	return true;
}

bool UGeoEntitySubsystem::RemoveSource(uint32 SourceId)
{
	const int32 Index = Sources.IndexOfByPredicate([SourceId](const TUniquePtr<IGeoEntitySource>& Source) { return Source->GetSourceId() == SourceId; });
	if (Index == INDEX_NONE) { return false; }
	Sources[Index]->Close();
	Sources.RemoveAt(Index);
	// Quello che resta in coda di questa sorgente si scarta (DrainQueue): i numeri delle sorgenti non tornano mai.
	RemovedSources.Add(SourceId);
	for (const FEntityKey& Key : Registry.RemoveSource(SourceId)) { ForgetEntity(Key); }
	if (bCameraAttached && CameraKey.Source == SourceId) { DetachCamera(); }
	return true;
}

bool UGeoEntitySubsystem::HasSource(uint32 SourceId) const
{
	return Sources.ContainsByPredicate([SourceId](const TUniquePtr<IGeoEntitySource>& Source) { return Source->GetSourceId() == SourceId; });
}

void UGeoEntitySubsystem::ForgetEntity(const FEntityKey& Key)
{
	DestroyVisual(Key);
	CommandedStores.Remove(Key);
	CommandedEngine.Remove(Key);
	ThermalTracks.Remove(Key);
	DamageStates.Remove(Key);
	DebrisSpawned.Remove(Key);
	if (bEntityHidden && HiddenKey == Key) { bEntityHidden = false; }
}

TArray<FString> UGeoEntitySubsystem::DescribeSources() const
{
	TArray<FString> Lines;
	const double Now = FPlatformTime::Seconds();
	for (const TUniquePtr<IGeoEntitySource>& Source : Sources)
	{
		const FGeoEntitySourceStatus Status = Source->GetStatus();
		const TCHAR* State = Status.State == EGeoSourceState::Receiving ? TEXT("ricevo")
			: Status.State == EGeoSourceState::Waiting ? TEXT("in attesa")
			: Status.State == EGeoSourceState::Error ? TEXT("ERRORE") : TEXT("ferma");
		FString Line = FString::Printf(TEXT("%s [%u]: %s - %s"), *Source->GetName(), Source->GetSourceId(), State, *Status.Message);
		if (Status.Messages > 0)
		{
			Line += FString::Printf(TEXT(" (%llu messaggi, l'ultimo %.1f s fa"), Status.Messages, Now - Status.LastMessageSeconds);
			if (Status.Retries > 0) { Line += FString::Printf(TEXT(", %llu letture rifatte"), Status.Retries); }
			Line += TEXT(")");
		}
		if (const FClockSync* Clock = Registry.ClockOf(Source->GetSourceId()))
		{
			Line += FString::Printf(TEXT("; tempo di simulazione %.2f s"), Clock->SimNow(Now));
			if (Clock->ResetCount() > 0) { Line += FString::Printf(TEXT(", ripartito %u volte"), Clock->ResetCount()); }
		}
		Lines.Add(Line);
	}
	return Lines;
}

// ============================================================================
//  Manopole e modelli
// ============================================================================

void UGeoEntitySubsystem::SetBlendSeconds(double InSeconds)
{
	Registry.Settings.BlendSeconds = FMath::Clamp(InSeconds, 0.0, 5.0);
}

void UGeoEntitySubsystem::SetLabelsEnabled(bool bInLabels)
{
	bLabels = bInLabels;
}

bool UGeoEntitySubsystem::LoadModelTable(const FString& Path, TArray<FString>& OutErrors)
{
	FModelTable Table;
	if (!Path.IsEmpty())
	{
		FString Full = Path;
		if (FPaths::IsRelative(Full)) { Full = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), Full); }
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Full))
		{
			OutErrors.Add(FString::Printf(TEXT("non riesco a leggere '%s'"), *Full));
			return false;
		}
		std::vector<FModelTableError> Errors;
		Table.Parse(std::string(TCHAR_TO_UTF8(*Text)), Errors);
		for (const FModelTableError& Error : Errors)
		{
			OutErrors.Add(FString::Printf(TEXT("riga %d: %s"), Error.Line, *ToFString(Error.Message)));
		}
		ModelTablePath = Full;
	}
	else
	{
		ModelTablePath.Reset();
	}
	Models = MoveTemp(Table);
	MissingAssets.Reset();
	// Gli attori si rifanno con la tabella nuova (alla prossima scelta).
	++ModelGeneration;
	DestroyAllVisuals();
	NextSelection = 0.0;
	return OutErrors.IsEmpty();
}

double UGeoEntitySubsystem::UndulationAt(const Core::FGeodetic& Where)
{
	const UWorld* World = GetWorld();
	const UGeoWaterSubsystem* Water = World ? World->GetSubsystem<UGeoWaterSubsystem>() : nullptr;
	double Undulation = 0.0;
	if (Water && Water->GetGeoidUndulation(Where.LonRad / Core::DegToRad, Where.LatRad / Core::DegToRad, Undulation))
	{
		return Undulation;
	}
	Stats.bGeoideDiRipiego = true;
	return Places::ItalyGeoidUndulationM;
}

// ============================================================================
//  Il frame
// ============================================================================

void UGeoEntitySubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Queue.IsValid()) { return; }
	const double Now = FPlatformTime::Seconds();

	DrainQueue(Now);
	// Un modello da file appena pronto: alla prossima scelta le entita' che lo aspettano lo ricevono.
	if (Library.IsValid() && Library->Tick() > 0) { NextSelection = 0.0; }
	if (Now >= NextExpire)
	{
		NextExpire = Now + EntityExpirePeriodS;
		for (const FEntityKey& Key : Registry.Expire(Now, TimeoutSeconds)) { ForgetEntity(Key); }
	}
	if (Now >= NextSelection)
	{
		NextSelection = Now + EntitySelectPeriodS;
		SelectActors(Now);
	}
	UpdateActors(Now);
	UpdateCollisions(Now);
	UpdateDamage(Now, DeltaTime);
	UpdateLights(Now);
	UpdateThermal(Now);
	UpdateFollow(Now);
	if (bShowDebugOverlay) { DrawDebug(Now); }

	Stats.Entita = static_cast<int32>(Registry.Num());
	Stats.Attori = Visuals.Num();
}

void UGeoEntitySubsystem::DrainQueue(double Now)
{
	FEntityUpdate Update;
	int64 Applied = 0;
	while (Queue->Dequeue(Update))
	{
		// Una sorgente tolta (RemoveSource) puo' aver lasciato aggiornamenti in coda: non devono ricreare le sue entita'.
		if (RemovedSources.Contains(Update.Key.Source)) { continue; }
		const uint64 LateBefore = Registry.Find(Update.Key) ? Registry.Find(Update.Key)->Late : 0;
		const uint32 SnapsBefore = Registry.Find(Update.Key) ? Registry.Find(Update.Key)->Track.Snaps() : 0;
		const EApplyResult Result = Registry.Apply(Update);
		if (Result == EApplyResult::Removed)
		{
			ForgetEntity(Update.Key);
			continue;
		}
		if (const FEntityRecord* Record = Registry.Find(Update.Key))
		{
			Stats.InRitardo += static_cast<int64>(Record->Late - LateBefore);
			Stats.Salti += static_cast<int64>(Record->Track.Snaps() - SnapsBefore);
		}
		++Applied;
	}
	Stats.Aggiornamenti += Applied;
	RateWindowCount += Applied;
	if (Now - RateWindowStart >= 1.0)
	{
		Stats.AggiornamentiAlSecondo = static_cast<float>(RateWindowCount / FMath::Max(Now - RateWindowStart, 1e-3));
		RateWindowStart = Now;
		RateWindowCount = 0;
	}
}

void UGeoEntitySubsystem::SelectActors(double Now)
{
	UWorld* World = GetWorld();
	const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	FVector Camera = FVector::ZeroVector;
	if (!Georeference || !Georeference->GetActiveViewLocation(Camera)) { return; }
	const Core::FEcef CameraEcef = Georeference->GetSnapshot().UnrealToEcef(Camera);

	// Tutte le entita' del registro, con la loro distanza adesso: i dati
	// costano poco, gli attori molto.
	TArray<FCandidate> Candidates;
	Candidates.Reserve(static_cast<int32>(Registry.Num()));
	Distances.Reset();
	int32 Fallbacks = 0;
	Registry.ForEach([&](const FEntityRecord& Record)
	{
		const FDrawnPose Pose = Registry.PoseAt(Record, Now);
		const double Distance = (Pose.Position - CameraEcef).Length();
		Distances.Add(Record.Key, Distance);
		const double Limit = Visuals.Contains(Record.Key) ? ActorRadiusM * EntityRadiusHysteresis : ActorRadiusM;
		if (Distance <= Limit) { Candidates.Add(FCandidate{ Record.Key, Distance }); }
		if (Models.Find(Record.Kind, Record.ModelId).bFallback) { ++Fallbacks; }
	});
	Stats.Ripieghi = Fallbacks;
	Candidates.Sort([](const FCandidate& A, const FCandidate& B) { return A.DistanceM < B.DistanceM; });
	if (Candidates.Num() > MaxActors) { Candidates.SetNum(MaxActors); }

	TSet<FEntityKey> Keep;
	for (const FCandidate& Candidate : Candidates) { Keep.Add(Candidate.Key); }
	TArray<FEntityKey> Drop;
	for (const TPair<FEntityKey, FVisual>& Pair : Visuals)
	{
		// Via chi e' lontano, e chi e' stato fatto con una tabella dei modelli vecchia.
		// E chi aspettava il suo modello da file, ora che e' pronto (o che non si legge).
		const bool bModelArrived = Pair.Value.bWaitingModel && Pair.Value.FileModel.IsValid() && Pair.Value.FileModel->State != EGeoModelState::Loading;
		if (!Keep.Contains(Pair.Key) || Pair.Value.ModelGeneration != ModelGeneration || !Pair.Value.Actor.IsValid() || bModelArrived)
		{
			Drop.Add(Pair.Key);
		}
	}
	for (const FEntityKey& Key : Drop) { DestroyVisual(Key); }

	for (const FCandidate& Candidate : Candidates)
	{
		if (FVisual* Existing = Visuals.Find(Candidate.Key))
		{
			// Il nome puo' cambiare (un nominativo nuovo): costa poco rifarlo qui.
			if (const FEntityRecord* Record = Registry.Find(Candidate.Key)) { Existing->LabelText = LabelText(*Record, *Existing); }
			continue;
		}
		const FEntityRecord* Record = Registry.Find(Candidate.Key);
		if (!Record) { continue; }
		FVisual& Visual = Visuals.Add(Candidate.Key);
		if (!SpawnActorFor(*Record, Visual)) { Visuals.Remove(Candidate.Key); }
	}

	// I modelli da file: i carichi sulle stazioni, poi switch e LOD secondo la camera di adesso.
	LastCamera = Camera;
	bHaveLastCamera = true;
	for (TPair<FEntityKey, FVisual>& Pair : Visuals)
	{
		if (Pair.Value.Parts.Num() == 0) { continue; }
		const FEntityRecord* Record = Registry.Find(Pair.Key);
		if (Record && Pair.Value.Actor.IsValid()) { SyncStores(Pair.Value.Actor.Get(), Pair.Value, *Record); }
		ApplyRig(Pair.Value, &Camera);
	}
}

bool UGeoEntitySubsystem::ComputeTransform(const FEntityRecord& Record, FVisual* Visual, double Now,
	FVector& OutLocation, FQuat& OutRotation, Core::FGeodetic& OutGeodetic) const
{
	const UWorld* World = GetWorld();
	const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	if (!Georeference) { return false; }
	const FGeoreferenceSnapshot Snapshot = Georeference->GetSnapshot();

	const FDrawnPose Pose = Registry.PoseAt(Record, Now);
	Core::FEcef Position = Pose.Position;
	OutGeodetic = Core::EcefToGeodetic(Position);
	if (Record.bClampToGround && Visual)
	{
		// Il terreno disegnato; se la tile non c'e', l'ultima quota nota.
		double Ground = 0.0;
		if (UGeoPositionHudSubsystem::GroundHeightAt(World, OutGeodetic.LonRad / Core::DegToRad, OutGeodetic.LatRad / Core::DegToRad, Ground))
		{
			Visual->GroundM = Ground;
			Visual->bHasGround = true;
		}
		if (Visual->bHasGround)
		{
			OutGeodetic.HeightM = Visual->GroundM;
			Position = Core::GeodeticToEcef(OutGeodetic);
		}
	}

	// L'assetto (M7): chi sta appoggiato segue la pendenza (quattro punti del terreno), una nave le onde.
	FQuatD Orientation = Pose.Orientation;
	const bool bShip = Record.Kind.Kind == 1 && Record.Kind.Domain == 3 && !Record.bClampToGround;
	if (Visual && bGroundAttitude && ((Record.bClampToGround && Visual->bHasGround) || bShip))
	{
		const double HalfLength = 0.4 * FMath::Max(0.5, Visual->BoundsMax[0] - Visual->BoundsMin[0]);
		const double HalfWidth = 0.4 * FMath::Max(0.5, Visual->BoundsMax[1] - Visual->BoundsMin[1]);
		FEuler Local = LocalEulerFromOrientation(OutGeodetic.LatRad, OutGeodetic.LonRad, Pose.Orientation);
		// Davanti a sinistra, davanti a destra, dietro a sinistra, dietro a destra: nel NED, girati dell'imbardata.
		const double Signs[4][2] = { { 1.0, -1.0 }, { 1.0, 1.0 }, { -1.0, -1.0 }, { -1.0, 1.0 } };
		const double CosYaw = FMath::Cos(Local.Yaw), SinYaw = FMath::Sin(Local.Yaw);
		const auto Corner = [&](int32 Index, double& OutNorth, double& OutEast)
		{
			const double X = Signs[Index][0] * HalfLength, Y = Signs[Index][1] * HalfWidth;
			OutNorth = X * CosYaw - Y * SinYaw;
			OutEast = X * SinYaw + Y * CosYaw;
		};
		if (!bShip)
		{
			// Il terreno: dieci volte al secondo (quattro quote costano), smussato.
			if (Now >= Visual->NextAttitude)
			{
				Visual->NextAttitude = Now + 0.1;
				double Heights[4];
				int32 Known = 0;
				for (int32 Index = 0; Index < 4; ++Index)
				{
					double North = 0.0, East = 0.0;
					Corner(Index, North, East);
					const double LatDeg = (OutGeodetic.LatRad + North / 6371000.0) / Core::DegToRad;
					const double LonDeg = (OutGeodetic.LonRad + East / (6371000.0 * FMath::Max(0.01, FMath::Cos(OutGeodetic.LatRad)))) / Core::DegToRad;
					Heights[Index] = Visual->GroundM;
					if (UGeoPositionHudSubsystem::GroundHeightAt(World, LonDeg, LatDeg, Heights[Index])) { ++Known; }
				}
				if (Known >= 3)
				{
					double Height = 0.0, Pitch = 0.0, Roll = 0.0;
					GeoWorld::Models::GroundPlane(Heights, HalfLength, HalfWidth, Height, Pitch, Roll);
					const double Blend = Visual->bHasAttitude ? 0.5 : 1.0;
					Visual->AttitudeHeightM += (Height - Visual->AttitudeHeightM) * Blend;
					Visual->AttitudePitchDeg += (Pitch - Visual->AttitudePitchDeg) * Blend;
					Visual->AttitudeRollDeg += (Roll - Visual->AttitudeRollDeg) * Blend;
					Visual->bHasAttitude = true;
				}
			}
			if (Visual->bHasAttitude)
			{
				OutGeodetic.HeightM = Visual->AttitudeHeightM;
				Position = Core::GeodeticToEcef(OutGeodetic);
				Local.Pitch = Visual->AttitudePitchDeg * Core::DegToRad;
				Local.Roll = Visual->AttitudeRollDeg * Core::DegToRad;
				Orientation = OrientationFromLocalEuler(OutGeodetic.LatRad, OutGeodetic.LonRad, Local);
			}
		}
		else if (const UGeoWaterSubsystem* Water = World->GetSubsystem<UGeoWaterSubsystem>())
		{
			// Le onde: l'altezza di Gerstner nei quattro punti dello scafo, con le coordinate del mondo di Unreal
			// (nord, est: le stesse del materiale dell'acqua). Il sussulto e' la media, poi beccheggio e rollio.
			double Heights[4];
			for (int32 Index = 0; Index < 4; ++Index)
			{
				double North = 0.0, East = 0.0;
				Corner(Index, North, East);
				const Core::FUnrealPos Hull = Snapshot.Georeference.EcefToUnreal(Position + NedToEcef(OutGeodetic.LatRad, OutGeodetic.LonRad, Core::FEcef{ North, East, 0.0 }));
				double DisplacedNorth = 0.0, DisplacedEast = 0.0;
				Water->GetWaveField().Displacement(Hull.X * Units::UuToMeters, Hull.Y * Units::UuToMeters, DisplacedNorth, DisplacedEast, Heights[Index]);
			}
			double Heave = 0.0, Pitch = 0.0, Roll = 0.0;
			GeoWorld::Models::GroundPlane(Heights, HalfLength, HalfWidth, Heave, Pitch, Roll);
			OutGeodetic.HeightM += Heave;
			Position = Core::GeodeticToEcef(OutGeodetic);
			Local.Pitch += Pitch * Core::DegToRad;
			Local.Roll += Roll * Core::DegToRad;
			Orientation = OrientationFromLocalEuler(OutGeodetic.LatRad, OutGeodetic.LonRad, Local);
		}
	}

	const Core::FUnrealPos Location = Snapshot.Georeference.EcefToUnreal(Position);
	OutLocation = FVector(Location.X, Location.Y, Location.Z);
	// Gli assi dell'attore direttamente nello spazio di Unreal: le righe sono
	// X, Y, Z (EntityFrames.h, trappola 3). Determinante +1: ToQuat e' lecito.
	const Core::FMat3 Axes = ActorAxesInUnreal(Snapshot.Georeference.GetEcefToUeBasis(), Orientation);
	const FMatrix Rotation(
		FPlane(Axes.M[0][0], Axes.M[0][1], Axes.M[0][2], 0.0),
		FPlane(Axes.M[1][0], Axes.M[1][1], Axes.M[1][2], 0.0),
		FPlane(Axes.M[2][0], Axes.M[2][1], Axes.M[2][2], 0.0),
		FPlane(0.0, 0.0, 0.0, 1.0));
	OutRotation = Rotation.ToQuat();
	return true;
}

void UGeoEntitySubsystem::UpdateActors(double Now)
{
	for (TPair<FEntityKey, FVisual>& Pair : Visuals)
	{
		AActor* Actor = Pair.Value.Actor.Get();
		const FEntityRecord* Record = Registry.Find(Pair.Key);
		if (!Actor || !Record) { continue; }
		FVector Location;
		FQuat Rotation;
		Core::FGeodetic Where;
		if (!ComputeTransform(*Record, &Pair.Value, Now, Location, Rotation, Where)) { continue; }
		Actor->SetActorLocationAndRotation(Location, Rotation);
		DriveVisual(Pair.Value, *Record, Now);
	}
}

void UGeoEntitySubsystem::DrawLabels(UCanvas* Canvas, APlayerController* /*Controller*/)
{
	if (!bLabels || Visuals.Num() == 0 || !Canvas || !Canvas->SceneView || !Canvas->SceneView->Family || !GEngine) { return; }
	// Solo i viewport di QUESTO mondo, una volta per vista (come il riquadro della posizione).
	const FSceneInterface* Scene = Canvas->SceneView->Family->Scene;
	if (!Scene || Scene->GetWorld() != GetWorld()) { return; }
	if (LastDrawnFrame == GFrameCounter && LastDrawnView == Canvas->SceneView) { return; }
	LastDrawnFrame = GFrameCounter;
	LastDrawnView = Canvas->SceneView;

	const UFont* Font = GEngine->GetSmallFont();
	if (!Font) { return; }
	const FVector Eye = Canvas->SceneView->ViewLocation;
	const FVector Look = Canvas->SceneView->ViewRotation.Vector();
	for (const TPair<FEntityKey, FVisual>& Pair : Visuals)
	{
		const AActor* Actor = Pair.Value.Actor.Get();
		if (!Actor || Pair.Value.LabelText.IsEmpty()) { continue; }
		const FVector Top = Actor->GetActorLocation() + Actor->GetActorUpVector() * (Pair.Value.ExtentM * EntityLabelAbove * Units::MetersToUu);
		const FVector ToLabel = Top - Eye;
		const double DistanceM = ToLabel.Size() * Units::UuToMeters;
		// Dietro la camera Project darebbe un punto a specchio: si salta.
		if (FVector::DotProduct(ToLabel, Look) <= 0.0 || DistanceM > EntityLabelMaxDistanceM) { continue; }
		const FVector Screen = Canvas->Project(Top);
		const FString Text = bShowDebugOverlay
			? FString::Printf(TEXT("%s  %.1f km"), *Pair.Value.LabelText, DistanceM / 1000.0)
			: Pair.Value.LabelText;
		FCanvasTextItem Item(FVector2D(Screen.X, Screen.Y), FText::FromString(Text), Font,
			Pair.Value.bFallback ? FLinearColor(1.0f, 0.5f, 1.0f) : FLinearColor::White);
		Item.bCentreX = true;
		Item.bCentreY = true;
		Item.EnableShadow(FLinearColor::Black);
		Canvas->DrawItem(Item);
	}
}

FString UGeoEntitySubsystem::LabelText(const FEntityRecord& Record, const FVisual& Visual) const
{
	FString Text = Record.Label.empty() ? FString::Printf(TEXT("#%llu"), Record.Key.Native) : ToFString(Record.Label);
	if (Visual.bFallback) { Text += FString::Printf(TEXT(" ? %s"), *ToFString(Record.Kind.Text())); }
	if (Visual.bWaitingModel) { Text += TEXT(" (modello in lettura)"); }
	else if (Visual.FileModel.IsValid() && Visual.FileModel->State == EGeoModelState::Failed) { Text += TEXT(" (modello non letto)"); }
	return Text;
}

// ============================================================================
//  Gli attori
// ============================================================================

UMaterialInterface* UGeoEntitySubsystem::MaterialFor(EForce Force, bool bFallback)
{
	if (!BaseMaterial.IsValid())
	{
		BaseMaterial.Reset(LoadObject<UMaterialInterface>(nullptr, EntityMaterialPath, nullptr, LOAD_NoWarn | LOAD_Quiet));
		if (!BaseMaterial.IsValid()) { return nullptr; }
	}
	const int32 Slot = bFallback ? 4 : FMath::Clamp(static_cast<int32>(Force), 0, 3);
	if (!ForceMaterials[Slot].IsValid())
	{
		UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(BaseMaterial.Get(), GetTransientPackage());
		// BasicShapeMaterial ha un solo parametro, "Color".
		Material->SetVectorParameterValue(TEXT("Color"), EntityForceColours[Slot]);
		ForceMaterials[Slot].Reset(Material);
	}
	return ForceMaterials[Slot].Get();
}

AActor* UGeoEntitySubsystem::SpawnActorFor(const FEntityRecord& Record, FVisual& Visual)
{
	UWorld* World = GetWorld();
	if (!World) { return nullptr; }
	if (!CubeMesh.IsValid())
	{
		CubeMesh.Reset(LoadObject<UStaticMesh>(nullptr, EntityCubePath, nullptr, LOAD_NoWarn | LOAD_Quiet));
		if (!CubeMesh.IsValid()) { return nullptr; }
	}

	const FModelMatch Match = Models.Find(Record.Kind, Record.ModelId);
	const FModelSpec* Spec = Match.Rule ? &Match.Rule->Model : nullptr;
	Visual.bFallback = Match.bFallback;
	Visual.ModelText = Spec ? ToFString(Spec->Text) : TEXT("box 3 3 3");
	Visual.ModelGeneration = ModelGeneration;

	// Un modello da file: lo chiede alla libreria (la chiave e' il file piu' le correzioni).
	if (Spec && Spec->IsFile() && Library.IsValid())
	{
		const FString Path = Library->ResolvePath(ToFString(Spec->File));
		Visual.FileModel = Library->Request(Path, Spec->FileOptions, Path + TEXT("|") + ToFString(Spec->Text));
		Visual.AutoAnimation = ToFString(Spec->Animation);
		Visual.bWaitingModel = Visual.FileModel->State == EGeoModelState::Loading;
		// Non si legge: la forma di serie, in magenta, come un ripiego.
		if (Visual.FileModel->State == EGeoModelState::Failed) { Visual.bFallback = true; }
	}

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.ObjectFlags |= RF_Transient;
	AActor* Actor = World->SpawnActor<AActor>(AActor::StaticClass(), SpawnParameters);
	if (!Actor) { return nullptr; }
	USceneComponent* Root = NewObject<USceneComponent>(Actor, TEXT("Root"));
	Root->SetMobility(EComponentMobility::Movable);
	Actor->SetRootComponent(Root);
	Root->RegisterComponent();
#if WITH_EDITOR
	Actor->SetActorLabel(FString::Printf(TEXT("Entita' %s"), *LabelText(Record, Visual)));
#endif

	UMaterialInterface* Material = MaterialFor(Record.Force, Visual.bFallback);
	const auto AddMesh = [&](UStaticMesh* Mesh, const FVector& RelativeLocation, const FVector& Scale)
	{
		UStaticMeshComponent* Component = NewObject<UStaticMeshComponent>(Actor);
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetStaticMesh(Mesh);
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetupAttachment(Root);
		Component->SetRelativeLocation(RelativeLocation);
		Component->SetRelativeScale3D(Scale);
		Component->RegisterComponent();
		return Component;
	};

	bool bBuilt = false;
	if (Visual.FileModel.IsValid() && Visual.FileModel->State == EGeoModelState::Ready && Visual.FileModel->Rig.IsValid())
	{
		BuildModelParts(Actor, Root, *Visual.FileModel, Visual);
		Visual.Collision = Visual.FileModel->Collision;
		Visual.Damage = Visual.FileModel->Damage;
		bBuilt = true;
		// L'animazione della regola ('anim'): in loop, ognuno a un punto diverso del giro (non tutti i radar in fase).
		const GeoWorld::Models::FModelRig& Rig = *Visual.FileModel->Rig;
		if (!Visual.AutoAnimation.IsEmpty())
		{
			const int32 Found = Rig.FindAnimation(std::string(TCHAR_TO_UTF8(*Visual.AutoAnimation)));
			if (Found >= 0)
			{
				const double Duration = Rig.Animations[static_cast<size_t>(Found)].Duration;
				Visual.Animation = Found;
				Visual.bAnimationLoop = true;
				Visual.AnimationSpeed = 1.0;
				Visual.AnimationStart = FPlatformTime::Seconds() - Duration * static_cast<double>(GetTypeHash(Record.Key) % 1000u) / 1000.0;
			}
			else
			{
				const FString Problem = FString::Printf(TEXT("%s: nessuna animazione '%s' (geo.Entities.ModelInfo per l'elenco)"),
					*Visual.FileModel->Path, *Visual.AutoAnimation);
				if (!ReportedProblems.Contains(Problem))
				{
					ReportedProblems.Add(Problem);
					UE_LOG(LogGeoWorld, Warning, TEXT("[GeoEntities] %s"), *Problem);
				}
			}
		}
	}
	else if (Spec && Spec->IsAsset())
	{
		const FString Path = ToFString(Spec->Asset);
		TStrongObjectPtr<UStaticMesh>* Cached = AssetMeshes.Find(Path);
		if (!Cached)
		{
			Cached = &AssetMeshes.Add(Path, TStrongObjectPtr<UStaticMesh>(LoadObject<UStaticMesh>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet)));
			if (!Cached->IsValid()) { MissingAssets.AddUnique(Path); }
		}
		if (Cached->IsValid())
		{
			AddMesh(Cached->Get(), FVector::ZeroVector, FVector::OneVector);
			// La scatola del suo contenitore: le forme di collisione.
			const FBoxSphereBounds Bounds = Cached->Get()->GetBounds();
			const FVector Center = Bounds.Origin * Units::UuToMeters, Size = Bounds.BoxExtent * (2.0 * Units::UuToMeters);
			Visual.Collision = EntityBoxCollision({ { Center.X, Center.Y, Center.Z, Size.X, Size.Y, Size.Z } });
			Visual.ExtentM = FMath::Max(1.0, Cached->Get()->GetBounds().SphereRadius * 2.0 * Units::UuToMeters);
			bBuilt = true;
		}
	}
	if (!bBuilt)
	{
		// Le scatole: il cubo del motore e' di 1 m, la scala e' la misura in metri.
		std::vector<FBoxPart> Parts = Spec && !Spec->IsAsset() && !Spec->IsFile() ? Spec->Parts : DefaultShape(Record.Kind);
		for (const FBoxPart& Part : Parts)
		{
			UStaticMeshComponent* Box = AddMesh(CubeMesh.Get(),
				FVector(Part.CenterX, Part.CenterY, Part.CenterZ) * Units::MetersToUu, FVector(Part.SizeX, Part.SizeY, Part.SizeZ));
			if (Material) { Box->SetMaterial(0, Material); }
		}
		FModelSpec Measure;
		Measure.Parts = Parts;
		std::vector<std::array<double, 6>> Boxes;
		for (const FBoxPart& Part : Parts) { Boxes.push_back({ Part.CenterX, Part.CenterY, Part.CenterZ, Part.SizeX, Part.SizeY, Part.SizeZ }); }
		Visual.Collision = EntityBoxCollision(Boxes);
		Visual.ExtentM = Measure.Extent();
	}

	// Il contenitore nell'attore: dal rig, o dalle scatole della forma di collisione (luci, effetti, assetto).
	if (Visual.FileModel.IsValid() && Visual.FileModel->Rig.IsValid() && Visual.Parts.Num() > 0)
	{
		for (int32 Axis = 0; Axis < 3; ++Axis)
		{
			Visual.BoundsMin[Axis] = Visual.FileModel->Rig->BoundsMin[Axis];
			Visual.BoundsMax[Axis] = Visual.FileModel->Rig->BoundsMax[Axis];
		}
	}
	else if (Visual.Collision.IsValid() && !Visual.Collision->Shapes.empty())
	{
		for (int32 Axis = 0; Axis < 3; ++Axis) { Visual.BoundsMin[Axis] = 1e30; Visual.BoundsMax[Axis] = -1e30; }
		for (const GeoWorld::Models::FCollisionShape& Shape : Visual.Collision->Shapes)
		{
			for (int32 Axis = 0; Axis < 3; ++Axis)
			{
				Visual.BoundsMin[Axis] = FMath::Min(Visual.BoundsMin[Axis], Shape.Local.T[Axis] - Shape.Half[Axis]);
				Visual.BoundsMax[Axis] = FMath::Max(Visual.BoundsMax[Axis], Shape.Local.T[Axis] + Shape.Half[Axis]);
			}
		}
	}
	// Le luci: quelle del descrittore, o quelle di serie del dominio; piu' i punti luce del file.
	{
		const bool bFileLights = Visual.FileModel.IsValid() && Visual.FileModel->Lights.IsValid() && Visual.Parts.Num() > 0;
		if (bFileLights && Visual.FileModel->Lights->bFromDescriptor) { Visual.Lights = Visual.FileModel->Lights; }
		else
		{
			GeoWorld::Models::FLightModel Lights = GeoWorld::Models::DefaultLights(Record.Kind.Kind, Record.Kind.Domain, Visual.BoundsMin, Visual.BoundsMax);
			if (bFileLights) { for (const GeoWorld::Models::FEntityLight& Light : Visual.FileModel->Lights->Lights) { Lights.Lights.push_back(Light); } }
			Visual.Lights = MakeShared<const GeoWorld::Models::FLightModel, ESPMode::ThreadSafe>(MoveTemp(Lights));
		}
	}
	// Senza modello da file: il danno di serie, con fumo e fuoco dall'alto della forma.
	if (!Visual.Damage.IsValid())
	{
		GeoWorld::Models::FDamageModel BoxDamage;
		BoxDamage.SmokePoints.push_back({ 0.0, 0.0, 0.35 * Visual.ExtentM });
		BoxDamage.FirePoints.push_back({ 0.0, 0.0, 0.2 * Visual.ExtentM });
		Visual.Damage = MakeShared<const GeoWorld::Models::FDamageModel, ESPMode::ThreadSafe>(MoveTemp(BoxDamage));
	}
	Visual.LabelText = LabelText(Record, Visual);
	Visual.Actor = Actor;
	return Actor;
}

void UGeoEntitySubsystem::DestroyVisual(const FEntityKey& Key)
{
	FVisual Visual;
	if (!Visuals.RemoveAndCopyValue(Key, Visual)) { return; }
	if (AActor* Actor = Visual.Actor.Get()) { Actor->Destroy(); }
}

void UGeoEntitySubsystem::DestroyAllVisuals()
{
	for (TPair<FEntityKey, FVisual>& Pair : Visuals)
	{
		if (AActor* Actor = Pair.Value.Actor.Get()) { Actor->Destroy(); }
	}
	Visuals.Empty();
}

// ============================================================================
//  Seguire
// ============================================================================

bool UGeoEntitySubsystem::Follow(const FString& What, FString& OutDescription)
{
	const FString Wanted = What.TrimStartAndEnd();
	const bool bNumber = Wanted.IsNumeric();
	const uint64 Number = bNumber ? FCString::Strtoui64(*Wanted, nullptr, 10) : 0;
	const FEntityRecord* Best = nullptr;
	double BestDistance = TNumericLimits<double>::Max();
	Registry.ForEach([&](const FEntityRecord& Record)
	{
		const bool bMatch = bNumber ? Record.Key.Native == Number : ToFString(Record.Label).Equals(Wanted, ESearchCase::IgnoreCase);
		if (!bMatch) { return; }
		const double* Distance = Distances.Find(Record.Key);
		const double D = Distance ? *Distance : 0.0;
		if (!Best || D < BestDistance) { Best = &Record; BestDistance = D; }
	});
	if (!Best) { return false; }
	DetachCamera();
	bFollowing = true;
	FollowedKey = Best->Key;
	FollowedLabel = Best->Label.empty() ? FString::Printf(TEXT("#%llu"), Best->Key.Native) : ToFString(Best->Label);
	OutDescription = FollowedLabel;
	return true;
}

bool UGeoEntitySubsystem::GetEntityWorldPose(const FEntityKey& Key, FVector& OutLocation, FQuat& OutRotation)
{
	const FEntityRecord* Record = Registry.Find(Key);
	if (!Record) { return false; }
	Core::FGeodetic Where;
	return ComputeTransform(*Record, Visuals.Find(Key), FPlatformTime::Seconds(), OutLocation, OutRotation, Where);
}

bool UGeoEntitySubsystem::GetEntityLabel(const FEntityKey& Key, FString& OutLabel) const
{
	const FEntityRecord* Record = Registry.Find(Key);
	if (!Record) { return false; }
	OutLabel = ToFString(Record->Label);
	return true;
}

bool UGeoEntitySubsystem::GetEntityPoseEcef(const FEntityKey& Key, Core::FEcef& OutPosition, FQuatD& OutOrientation) const
{
	const FEntityRecord* Record = Registry.Find(Key);
	if (!Record) { return false; }
	const FDrawnPose Pose = Registry.PoseAt(*Record, FPlatformTime::Seconds());
	OutPosition = Pose.Position;
	OutOrientation = Pose.Orientation;
	const FVisual* Visual = Visuals.Find(Key);
	if (Record->bClampToGround && Visual && Visual->bHasGround)
	{
		Core::FGeodetic Where = Core::EcefToGeodetic(Pose.Position);
		Where.HeightM = Visual->GroundM;
		OutPosition = Core::GeodeticToEcef(Where);
	}
	return true;
}

void UGeoEntitySubsystem::AttachCamera(const FEntityKey& Key, const FVector& OffsetBodyM, const FRotator& RelativeDeg, double HorizontalFovDeg, bool bHideEntity)
{
	if (bEntityHidden && (HiddenKey != Key || !bHideEntity)) { ShowHiddenEntity(); }
	bCameraAttached = true;
	bFollowing = false;
	CameraKey = Key;
	CameraOffsetM = OffsetBodyM;
	CameraRelative = RelativeDeg;
	CameraFovDeg = HorizontalFovDeg;
	bCameraHidesEntity = bHideEntity;
}

bool UGeoEntitySubsystem::GetEntityViewPose(const FEntityKey& Key, const FVector& OffsetBodyM, const FRotator& RelativeDeg, FVector& OutLocation,
	FQuat& OutRotation)
{
	FVector Location;
	FQuat Rotation;
	if (!GetEntityWorldPose(Key, Location, Rotation)) { return false; }
	EntityViewPose(Location, Rotation, OffsetBodyM, RelativeDeg, OutLocation, OutRotation);
	return true;
}

void UGeoEntitySubsystem::DetachCamera()
{
	bCameraAttached = false;
	ShowHiddenEntity();
}

void UGeoEntitySubsystem::ShowHiddenEntity()
{
	if (!bEntityHidden) { return; }
	bEntityHidden = false;
	if (FVisual* Visual = Visuals.Find(HiddenKey))
	{
		if (AActor* Actor = Visual->Actor.Get()) { Actor->SetActorHiddenInGame(false); }
	}
}

void UGeoEntitySubsystem::UpdateAttachedCamera(double Now)
{
	UWorld* World = GetWorld();
	APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
	APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	const FEntityRecord* Record = Registry.Find(CameraKey);
	if (!Record || !Pawn) { return; }
	FVisual* Visual = Visuals.Find(CameraKey);
	FVector Location;
	FQuat Rotation;
	Core::FGeodetic Where;
	if (!ComputeTransform(*Record, Visual, Now, Location, Rotation, Where)) { return; }
	FVector ViewLocation;
	FQuat ViewRotation;
	EntityViewPose(Location, Rotation, CameraOffsetM, CameraRelative, ViewLocation, ViewRotation);
	Pawn->SetActorLocation(ViewLocation);
	Player->SetControlRotation(ViewRotation.Rotator());
	if (CameraFovDeg > 1.0 && Player->PlayerCameraManager)
	{
		Player->PlayerCameraManager->SetFOV(static_cast<float>(FMath::Clamp(CameraFovDeg, 5.0, 170.0)));
	}
	// Nascosta a ogni frame: un attore rifatto (usci' dal raggio e rientro') nasce visibile.
	AActor* Actor = Visual ? Visual->Actor.Get() : nullptr;
	if (Actor && bCameraHidesEntity)
	{
		if (!Actor->IsHidden()) { Actor->SetActorHiddenInGame(true); }
		bEntityHidden = true;
		HiddenKey = CameraKey;
	}
}

void UGeoEntitySubsystem::UpdateFollow(double Now)
{
	if (bCameraAttached) { UpdateAttachedCamera(Now); return; }
	if (!bFollowing) { return; }
	const FEntityRecord* Record = Registry.Find(FollowedKey);
	UWorld* World = GetWorld();
	APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
	APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	if (!Record || !Pawn)
	{
		if (!Record) { bFollowing = false; }
		return;
	}
	FVector Location;
	FQuat Rotation;
	Core::FGeodetic Where;
	FVisual* Visual = Visuals.Find(FollowedKey);
	if (!ComputeTransform(*Record, Visual, Now, Location, Rotation, Where)) { return; }

	// Dietro (secondo la rotta, non il muso: un aereo che rolla non fa
	// rollare la camera) e sopra, guardandola.
	const UGeoreferenceSubsystem* Georeference = World->GetSubsystem<UGeoreferenceSubsystem>();
	if (!Georeference) { return; }
	const Core::FEcef UpEcef = Core::GeodeticSurfaceNormal(Where);
	const FVector Up = ToVector(Georeference->GetSnapshot().Georeference.GetEcefToUeBasis().Transform(UpEcef)).GetSafeNormal();
	FVector Forward = Rotation.GetAxisX();
	Forward = (Forward - Up * FVector::DotProduct(Forward, Up)).GetSafeNormal();
	if (Forward.IsNearlyZero()) { Forward = Rotation.GetAxisZ(); }
	const double Extent = Visual ? Visual->ExtentM : 5.0;
	const double Back = FMath::Max(Extent * EntityFollowBack, EntityFollowBackMinM);
	const double Above = FMath::Max(Extent * EntityFollowUp, EntityFollowUpMinM);
	const FVector Eye = Location - Forward * (Back * Units::MetersToUu) + Up * (Above * Units::MetersToUu);
	Pawn->SetActorLocation(Eye);
	Player->SetControlRotation((Location - Eye).Rotation());
}

// ============================================================================
//  Diagnostica
// ============================================================================

void UGeoEntitySubsystem::DrawDebug(double Now) const
{
	UWorld* World = GetWorld();
	const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	if (!Georeference) { return; }
	const FGeoreferenceSnapshot Snapshot = Georeference->GetSnapshot();
	const Core::FMat3& Basis = Snapshot.Georeference.GetEcefToUeBasis();
	for (const TPair<FEntityKey, FVisual>& Pair : Visuals)
	{
		const FEntityRecord* Record = Registry.Find(Pair.Key);
		const AActor* Actor = Pair.Value.Actor.Get();
		if (!Record || !Actor) { continue; }
		const FDrawnPose Pose = Registry.PoseAt(*Record, Now);
		const FVector From = Actor->GetActorLocation();
		// Dove sara' fra un secondo (verde), e se c'e' un rientro in corso dove
		// dice l'ultimo aggiornamento (giallo): la distanza e' l'errore che si
		// sta smaltendo. Rosso: non arrivano aggiornamenti da troppo.
		const FVector Velocity = ToVector(Basis.Transform(Pose.Velocity)) * Units::MetersToUu;
		DrawDebugLine(World, From, From + Velocity, Pose.bStale ? FColor::Red : FColor::Green, false, -1.0f, 0, 3.0f);
		if (Pose.BlendRemaining > 0.0)
		{
			const Core::FUnrealPos Truth = Snapshot.Georeference.EcefToUnreal(Pose.TruthPosition);
			DrawDebugLine(World, From, FVector(Truth.X, Truth.Y, Truth.Z), FColor::Yellow, false, -1.0f, 0, 2.0f);
		}
	}
}

TArray<FString> UGeoEntitySubsystem::DescribeEntities(int32 MaxLines) const
{
	TArray<const FEntityRecord*> All;
	Registry.ForEach([&](const FEntityRecord& Record) { All.Add(&Record); });
	All.Sort([this](const FEntityRecord& A, const FEntityRecord& B)
	{
		const double* Da = Distances.Find(A.Key);
		const double* Db = Distances.Find(B.Key);
		return (Da ? *Da : 1e30) < (Db ? *Db : 1e30);
	});

	TArray<FString> Lines;
	const double Now = FPlatformTime::Seconds();
	for (const FEntityRecord* Record : All)
	{
		if (Lines.Num() >= MaxLines) { break; }
		const FDrawnPose Pose = Registry.PoseAt(*Record, Now);
		const Core::FGeodetic Where = Core::EcefToGeodetic(Pose.Position);
		const double Lat = Where.LatRad / Core::DegToRad, Lon = Where.LonRad / Core::DegToRad;
		const FEcef Ned = EcefToNed(Where.LatRad, Where.LonRad, Pose.Velocity);
		const double Course = FMath::RadiansToDegrees(std::atan2(Ned.Y, Ned.X));
		const FModelMatch Model = Models.Find(Record->Kind, Record->ModelId);
		const double* Distance = Distances.Find(Record->Key);
		const FVisual* Visual = Visuals.Find(Record->Key);
		FString Label = Record->Label.empty() ? FString::Printf(TEXT("#%llu"), Record->Key.Native) : ToFString(Record->Label);
		Lines.Add(FString::Printf(
			TEXT("  %-12s %-17s %s%s  %.5f %.5f  %5.0f m%s  %5.1f m/s rotta %3.0f  %s  a %.1f km%s  %.1f s fa"),
			*Label, *ToFString(Record->Kind.Text()),
			Model.Rule ? *ToFString(Model.Rule->Model.Text) : TEXT("box 3 3 3"), Model.bFallback ? TEXT(" (ripiego)") : TEXT(""),
			Lat, Lon, Where.HeightM, Record->bClampToGround ? TEXT(" (al suolo)") : TEXT(""),
			Pose.Velocity.Length(), Course < 0.0 ? Course + 360.0 : Course,
			UTF8_TO_TCHAR(DeadReckoningName(Record->Track.Algorithm())),
			Distance ? *Distance / 1000.0 : -1.0, Visual ? TEXT(", a schermo") : TEXT(""),
			Now - Record->LastHeardSeconds));
	}
	return Lines;
}

FString UGeoEntitySubsystem::DescribeForHud() const
{
	if (Sources.Num() == 0 && Registry.Num() == 0) { return FString(); }
	FString Text = FString::Printf(TEXT("%d, %d a schermo"), static_cast<int32>(Registry.Num()), Visuals.Num());
	if (Stats.Ripieghi > 0) { Text += FString::Printf(TEXT(", %d con la forma di ripiego"), Stats.Ripieghi); }
	for (const TUniquePtr<IGeoEntitySource>& Source : Sources)
	{
		const EGeoSourceState State = Source->GetStatus().State;
		Text += State == EGeoSourceState::Receiving ? TEXT("; ricevo")
			: State == EGeoSourceState::Waiting ? TEXT("; aspetto la sorgente")
			: State == EGeoSourceState::Error ? TEXT("; ERRORE (geo.Entities.List)") : TEXT("; ferma");
	}
	const int32 Loading = Library.IsValid() ? Library->NumLoading() : 0;
	if (Loading > 0) { Text += FString::Printf(TEXT("; %d modelli in lettura"), Loading); }
	return Text;
}

FString UGeoEntitySubsystem::DescribeFollowed() const
{
	if (!bFollowing) { return FString(); }
	const FEntityRecord* Record = Registry.Find(FollowedKey);
	if (!Record) { return FString(); }
	const FDrawnPose Pose = Registry.PoseAt(*Record, FPlatformTime::Seconds());
	const Core::FGeodetic Where = Core::EcefToGeodetic(Pose.Position);
	return FString::Printf(TEXT("%s, %.0f m/s (%.0f km/h), quota %.0f m"), *FollowedLabel, Pose.Velocity.Length(),
		Pose.Velocity.Length() * 3.6, Where.HeightM);
}

// ============================================================================
//  I modelli da file (docs/modelli-design.md)
// ============================================================================

void UGeoEntitySubsystem::BuildModelParts(AActor* Actor, USceneComponent* Root, const FGeoLoadedModel& Model, FVisual& Visual)
{
	const GeoWorld::Models::FModelRig& Rig = *Model.Rig;
	// Il rig e' in metri: un componente scalato di 100 sotto la radice, e sotto
	// le parti con le loro trasformazioni in metri, come le da' il rig.
	USceneComponent* ModelRoot = NewObject<USceneComponent>(Actor, TEXT("Modello"));
	ModelRoot->SetMobility(EComponentMobility::Movable);
	ModelRoot->SetupAttachment(Root);
	ModelRoot->SetRelativeScale3D(FVector(Units::MetersToUu));
	ModelRoot->RegisterComponent();
	Visual.ModelRoot = ModelRoot;

	Visual.RigState = GeoWorld::Models::DefaultRigState(Rig);
	// Chi muove le parti riparte da capo: i valori dei DOF del file, nessun comando.
	GeoWorld::Models::InitDrive(Rig, EntityDescriptorOf(Model), Visual.Drive, FPlatformTime::Seconds());
	Visual.Parts.Reset();
	Visual.Cables.Reset();
	Visual.Stores.Reset();
	for (int32 Index = 0; Index < static_cast<int32>(Rig.Parts.size()); ++Index)
	{
		const GeoWorld::Models::FRigPart& Part = Rig.Parts[static_cast<size_t>(Index)];
		// Le madri vengono sempre prima delle figlie (il rig e' in ordine di visita).
		USceneComponent* Parent = ModelRoot;
		if (Part.Parent >= 0 && Visual.Parts.IsValidIndex(Part.Parent) && Visual.Parts[Part.Parent].IsValid()) { Parent = Visual.Parts[Part.Parent].Get(); }
		UStaticMesh* Mesh = Model.PartMeshes.IsValidIndex(Index) ? Model.PartMeshes[Index].Get() : nullptr;
		USceneComponent* Component = nullptr;
		if (Mesh)
		{
			UStaticMeshComponent* MeshComponent = NewObject<UStaticMeshComponent>(Actor);
			MeshComponent->SetStaticMesh(Mesh);
			MeshComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Component = MeshComponent;
		}
		else
		{
			Component = NewObject<USceneComponent>(Actor);
		}
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetupAttachment(Parent);
		Component->SetRelativeTransform(AffineToTransform(GeoWorld::Models::PartTransform(Part, Visual.RigState, static_cast<size_t>(Index))));
		Component->RegisterComponent();
		Visual.Parts.Add(Component);
	}
	Visual.ExtentM = Rig.Extent();
	BuildCables(Actor, Visual);
	// La visibilita' (switch, LOD) la decide la scelta degli attori subito dopo, con la camera.
	ApplyRig(Visual, nullptr);
}

void UGeoEntitySubsystem::ApplyRig(FVisual& Visual, const FVector* Camera) const
{
	const AActor* Actor = Visual.Actor.Get();
	if (!Actor || !Visual.FileModel.IsValid() || !Visual.FileModel->Rig.IsValid()) { return; }
	const GeoWorld::Models::FModelRig& Rig = *Visual.FileModel->Rig;
	// La camera nel sistema della radice del modello (metri): la distanza dei LOD.
	double CameraRoot[3] = { 0.0, 0.0, 0.0 };
	if (Camera)
	{
		const FVector Local = Actor->GetActorTransform().InverseTransformPosition(*Camera) * Units::UuToMeters;
		CameraRoot[0] = Local.X; CameraRoot[1] = Local.Y; CameraRoot[2] = Local.Z;
	}
	for (int32 Index = 0; Index < Visual.Parts.Num() && Index < static_cast<int32>(Rig.Parts.size()); ++Index)
	{
		USceneComponent* Component = Visual.Parts[Index].Get();
		if (!Component) { continue; }
		const GeoWorld::Models::FRigPart& Part = Rig.Parts[static_cast<size_t>(Index)];
		// Si muovono i DOF, le parti animate e quelle che il descrittore nomina (la radice no: e' il sistema di tutto).
		if (Part.Kind != GeoWorld::Models::EPartKind::Static || Part.bArticulated)
		{
			Component->SetRelativeTransform(AffineToTransform(GeoWorld::Models::PartTransform(Part, Visual.RigState, static_cast<size_t>(Index))));
		}
		if (Camera && (!Part.Switches.empty() || !Part.Lods.empty()))
		{
			// Una parte volata via (il danno) resta nascosta.
			const bool bVisible = GeoWorld::Models::IsPartVisible(Rig, Part, Visual.RigState, CameraRoot) && !Visual.HiddenParts.Contains(Index);
			if (Component->IsVisible() != bVisible) { Component->SetVisibility(bVisible, false); }
		}
	}
}

const UGeoEntitySubsystem::FVisual* UGeoEntitySubsystem::FindVisual(const FString& Who, FString& OutLabel) const
{
	const FString Wanted = Who.TrimStartAndEnd();
	const bool bNumber = Wanted.IsNumeric();
	const uint64 Number = bNumber ? FCString::Strtoui64(*Wanted, nullptr, 10) : 0;
	const FVisual* Best = nullptr;
	double BestDistance = TNumericLimits<double>::Max();
	Registry.ForEach([&](const FEntityRecord& Record)
	{
		const FString Label = Record.Label.empty() ? FString::Printf(TEXT("#%llu"), Record.Key.Native) : ToFString(Record.Label);
		const bool bMatch = bNumber ? Record.Key.Native == Number : Label.Equals(Wanted, ESearchCase::IgnoreCase);
		const FVisual* Visual = bMatch ? Visuals.Find(Record.Key) : nullptr;
		if (!Visual) { return; }
		const double* Distance = Distances.Find(Record.Key);
		const double D = Distance ? *Distance : 0.0;
		if (!Best || D < BestDistance) { Best = Visual; BestDistance = D; OutLabel = Label; }
	});
	return Best;
}

UGeoEntitySubsystem::FVisual* UGeoEntitySubsystem::FindVisual(const FString& Who, FString& OutLabel)
{
	return const_cast<FVisual*>(static_cast<const UGeoEntitySubsystem*>(this)->FindVisual(Who, OutLabel));
}

void UGeoEntitySubsystem::SetModelFolder(const FString& Folder)
{
	if (!Library.IsValid()) { return; }
	Library->SetFolder(Folder);
	ReloadModels();
}

FString UGeoEntitySubsystem::GetModelFolder() const
{
	return Library.IsValid() ? Library->GetFolder() : FString();
}

void UGeoEntitySubsystem::ReloadModels()
{
	// Prima gli attori (tengono i modelli), poi la libreria.
	DestroyAllVisuals();
	if (Library.IsValid()) { Library->Clear(); }
	NextSelection = 0.0;
}

FString UGeoEntitySubsystem::GetModelMaterialProblem() const
{
	return Library.IsValid() ? Library->GetMaterialProblem() : FString();
}

TArray<FString> UGeoEntitySubsystem::DescribeFileModels() const
{
	TArray<FString> Lines;
	if (!Library.IsValid()) { return Lines; }
	Library->ForEach([&Lines](const FGeoLoadedModel& Model)
	{
		if (Model.State == EGeoModelState::Loading)
		{
			Lines.Add(FString::Printf(TEXT("  %s: in lettura"), *Model.Path));
		}
		else if (Model.State == EGeoModelState::Failed)
		{
			Lines.Add(FString::Printf(TEXT("  %s: NON LETTO - %s"), *Model.Path, *Model.Error));
		}
		else
		{
			const GeoWorld::Models::FModelRig& Rig = *Model.Rig;
			Lines.Add(FString::Printf(TEXT("  %s: %s, %d parti (%d DOF, %d animate, %d switch), %d animazioni, %d triangoli, lungo %.1f m, %d texture%s, %.2f s"),
				*Model.Path, UTF8_TO_TCHAR(Rig.Format.c_str()), static_cast<int32>(Rig.Parts.size()), static_cast<int32>(Rig.DofCount()),
				static_cast<int32>(Rig.AnimatedCount()), static_cast<int32>(Rig.Switches.size()), static_cast<int32>(Rig.Animations.size()),
				static_cast<int32>(Rig.TriangleCount()), Rig.Extent(), Model.Textures.Num(),
				Model.MissingTextures > 0 ? *FString::Printf(TEXT(" (%d mancanti)"), Model.MissingTextures) : TEXT(""), Model.LoadSeconds));
		}
		for (const FString& Warning : Model.Warnings) { Lines.Add(TEXT("      avviso: ") + Warning); }
	});
	return Lines;
}

bool UGeoEntitySubsystem::InspectModelFile(const FString& File, TArray<FString>& OutLines) const
{
	if (!Library.IsValid()) { return false; }
	const FString Path = Library->ResolvePath(File);
	GeoWorld::Models::FLoadOptions Load;
	Load.TextureIndex = Library->GetFolderIndex();
	GeoWorld::Models::FModel Model;
	std::string Error;
	if (!GeoWorld::Models::LoadModelFile(std::string(TCHAR_TO_UTF8(*Path)), FGeoModelLibrary::FileAccess(), Model, Error, Load))
	{
		OutLines.Add(FString::Printf(TEXT("%s: %s"), *Path, *ToFString(Error)));
		return false;
	}
	// Il descrittore accanto al modello (o quello automatico): il rig come lo fa la libreria, con le parti che nomina.
	GeoWorld::Models::FModelDescriptor Descriptor;
	FString DescriptorSource = TEXT("automatico (dai nomi delle parti)");
	{
		const std::string Beside = GeoWorld::Models::DescriptorPathBeside(std::string(TCHAR_TO_UTF8(*Path)));
		const std::function<bool(const std::string&, std::vector<uint8_t>&)> ReadFile = FGeoModelLibrary::FileAccess().Read;
		std::vector<uint8_t> Text;
		std::string DescriptorError;
		bool bRead = false;
		if (ReadFile(Beside, Text))
		{
			bRead = GeoWorld::Models::ParseModelDescriptor(std::string(Text.begin(), Text.end()), Descriptor, DescriptorError);
			if (bRead) { DescriptorSource = ToFString(Beside); }
			else { OutLines.Add(FString::Printf(TEXT("  ERRORE nel descrittore %s: %s (si usa quello automatico)"), *ToFString(Beside), *ToFString(DescriptorError))); }
		}
		if (!bRead) { Descriptor = GeoWorld::Models::AutoDescriptor(Model); }
	}
	GeoWorld::Models::FRigOptions RigOptions;
	RigOptions.KeepNodes = Descriptor.NamedParts();
	GeoWorld::Models::FModelRig Rig = GeoWorld::Models::BuildRig(Model, RigOptions);
	const GeoWorld::Models::FBoundDescriptor Bound = GeoWorld::Models::BindDescriptor(Descriptor, Rig);
	OutLines.Add(FString::Printf(TEXT("%s: %s, %d nodi, %d triangoli, %d materiali, %d punti luce"), *Path, *ToFString(Model.Format),
		static_cast<int32>(Model.Nodes.size()), static_cast<int32>(Model.TriangleCount()), static_cast<int32>(Model.Materials.size()),
		static_cast<int32>(Model.LightPoints.size())));
	OutLines.Add(FString::Printf(TEXT("  misure (avanti, destra, alto): %.2f x %.2f x %.2f m; %d parti, %d DOF, %d animate, %d switch/sequenze"),
		Rig.BoundsMax[0] - Rig.BoundsMin[0], Rig.BoundsMax[1] - Rig.BoundsMin[1], Rig.BoundsMax[2] - Rig.BoundsMin[2],
		static_cast<int32>(Rig.Parts.size()), static_cast<int32>(Rig.DofCount()), static_cast<int32>(Rig.AnimatedCount()),
		static_cast<int32>(Rig.Switches.size())));
	for (const GeoWorld::Models::FRigPart& Part : Rig.Parts)
	{
		if (Part.Kind != GeoWorld::Models::EPartKind::Dof) { continue; }
		const GeoWorld::Models::FDof& D = Part.Dof;
		OutLines.Add(FString::Printf(TEXT("  DOF '%s': imbardata %.0f..%.0f, beccheggio %.0f..%.0f, rollio %.0f..%.0f"), *ToFString(Part.Name),
			D.Rotate[2].Min, D.Rotate[2].Max, D.Rotate[0].Min, D.Rotate[0].Max, D.Rotate[1].Min, D.Rotate[1].Max));
	}
	for (const GeoWorld::Models::FRigSwitch& Switch : Rig.Switches)
	{
		OutLines.Add(FString::Printf(TEXT("  %s '%s': %d figli, %d maschere"), Switch.bSequence ? TEXT("sequenza") : TEXT("switch"),
			*ToFString(Switch.Name), Switch.ChildCount, Switch.MaskCount()));
	}
	for (const GeoWorld::Models::FModelTexture& Texture : Model.Textures)
	{
		const FString Where = !Texture.Embedded.empty() ? FString::Printf(TEXT("dentro il file (%d byte)"), static_cast<int32>(Texture.Embedded.size()))
			: Texture.Resolved.empty() ? FString(TEXT("NON TROVATA")) : ToFString(Texture.Resolved);
		OutLines.Add(FString::Printf(TEXT("  texture %s: %s"), *ToFString(Texture.Path), *Where));
	}
	for (size_t Index = 0; Index < Rig.Animations.size(); ++Index)
	{
		const GeoWorld::Models::FRigAnimation& Animation = Rig.Animations[Index];
		OutLines.Add(FString::Printf(TEXT("  animazione %d '%s': %.2f s, %d canali"), static_cast<int32>(Index), *ToFString(Animation.Name),
			Animation.Duration, static_cast<int32>(Animation.Channels.size())));
	}
	for (const std::string& Warning : Model.Warnings) { OutLines.Add(TEXT("  avviso: ") + ToFString(Warning)); }
	DescribeDescriptor(Rig, Bound, DescriptorSource, nullptr, OutLines);
	return true;
}

bool UGeoEntitySubsystem::DescribeEntityRig(const FString& Who, TArray<FString>& OutLines) const
{
	FString Label;
	const FVisual* Visual = FindVisual(Who, Label);
	if (!Visual) { OutLines.Add(FString::Printf(TEXT("'%s': nessuna entita' a schermo con questo nome"), *Who)); return false; }
	if (!Visual->FileModel.IsValid() || !Visual->FileModel->Rig.IsValid())
	{
		OutLines.Add(FString::Printf(TEXT("%s: non ha un modello da file (%s)"), *Label, *Visual->ModelText));
		return false;
	}
	const GeoWorld::Models::FModelRig& Rig = *Visual->FileModel->Rig;
	OutLines.Add(FString::Printf(TEXT("%s: %s"), *Label, *Visual->FileModel->Path));
	for (size_t Index = 0; Index < Rig.Parts.size(); ++Index)
	{
		const GeoWorld::Models::FRigPart& Part = Rig.Parts[Index];
		if (Part.Kind != GeoWorld::Models::EPartKind::Dof || Index >= Visual->RigState.Dofs.size()) { continue; }
		const GeoWorld::Models::FDofValues& V = Visual->RigState.Dofs[Index];
		const GeoWorld::Models::FDof& D = Part.Dof;
		OutLines.Add(FString::Printf(TEXT("  DOF '%s': imbardata %.1f (%.0f..%.0f), beccheggio %.1f (%.0f..%.0f), rollio %.1f (%.0f..%.0f)"),
			*ToFString(Part.Name), V.Rotate[2], D.Rotate[2].Min, D.Rotate[2].Max, V.Rotate[0], D.Rotate[0].Min, D.Rotate[0].Max,
			V.Rotate[1], D.Rotate[1].Min, D.Rotate[1].Max));
	}
	for (size_t Index = 0; Index < Rig.Switches.size(); ++Index)
	{
		const GeoWorld::Models::FRigSwitch& Switch = Rig.Switches[Index];
		const int32 Mask = Index < Visual->RigState.Masks.size() ? Visual->RigState.Masks[Index] : 0;
		OutLines.Add(FString::Printf(TEXT("  %s '%s': maschera %d di %d"), Switch.bSequence ? TEXT("sequenza") : TEXT("switch"),
			*ToFString(Switch.Name), Mask, Switch.MaskCount()));
	}
	for (size_t Index = 0; Index < Rig.Animations.size(); ++Index)
	{
		const GeoWorld::Models::FRigAnimation& Animation = Rig.Animations[Index];
		const bool bPlaying = Visual->Animation == static_cast<int32>(Index);
		OutLines.Add(FString::Printf(TEXT("  animazione %d '%s': %.2f s%s"), static_cast<int32>(Index), *ToFString(Animation.Name), Animation.Duration,
			bPlaying ? (Visual->bAnimationLoop ? TEXT(" (gira, in loop)") : TEXT(" (gira)")) : TEXT("")));
	}
	DescribeDescriptor(Rig, EntityDescriptorOf(*Visual->FileModel), Visual->FileModel->DescriptorSource, Visual, OutLines);
	return true;
}

bool UGeoEntitySubsystem::SetEntityDof(const FString& Who, const FString& Dof, const TArray<double>& Values, FString& OutMessage)
{
	FString Label;
	FVisual* Visual = FindVisual(Who, Label);
	if (!Visual || !Visual->FileModel.IsValid() || !Visual->FileModel->Rig.IsValid())
	{
		OutMessage = FString::Printf(TEXT("'%s': nessuna entita' a schermo con un modello da file"), *Who);
		return false;
	}
	const GeoWorld::Models::FModelRig& Rig = *Visual->FileModel->Rig;
	int32 Found = -1;
	for (size_t Index = 0; Index < Rig.Parts.size(); ++Index)
	{
		if (Rig.Parts[Index].Kind == GeoWorld::Models::EPartKind::Dof && ToFString(Rig.Parts[Index].Name).Equals(Dof, ESearchCase::IgnoreCase))
		{
			Found = static_cast<int32>(Index);
			break;
		}
	}
	if (Found < 0 || static_cast<size_t>(Found) >= Visual->RigState.Dofs.size())
	{
		OutMessage = FString::Printf(TEXT("%s: nessun DOF '%s' (geo.Entities.Dof %s per l'elenco)"), *Label, *Dof, *Who);
		return false;
	}
	// Si cambia la BASE del DOF: le articolazioni (protocolli, comandi, regole) si sommano sopra.
	GeoWorld::Models::FRigDrive& Drive = Visual->Drive;
	if (!Drive.bInitialized || Drive.DofBase.size() != Rig.Parts.size())
	{
		GeoWorld::Models::InitDrive(Rig, EntityDescriptorOf(*Visual->FileModel), Drive, FPlatformTime::Seconds());
	}
	GeoWorld::Models::FDofValues V = Drive.DofBase[static_cast<size_t>(Found)];
	// L'ordine dei valori: imbardata, beccheggio, rollio (gradi), poi x, y, z (m) nel sistema del DOF.
	if (Values.Num() >= 1) { V.Rotate[2] = Values[0]; }
	if (Values.Num() >= 2) { V.Rotate[0] = Values[1]; }
	if (Values.Num() >= 3) { V.Rotate[1] = Values[2]; }
	for (int32 Axis = 0; Axis < 3; ++Axis) { if (Values.Num() >= 4 + Axis) { V.Translate[Axis] = Values[3 + Axis]; } }
	const GeoWorld::Models::FRigPart& Part = Rig.Parts[static_cast<size_t>(Found)];
	V = GeoWorld::Models::ClampDof(Part.Dof, V);
	Drive.DofBase[static_cast<size_t>(Found)] = V;
	// Senza niente che guidi il rig a ogni frame, questo e' il valore; altrimenti lo rifa' il prossimo frame.
	Visual->RigState.Dofs[static_cast<size_t>(Found)] = V;
	ApplyRig(*Visual, nullptr);
	OutMessage = FString::Printf(TEXT("%s, DOF '%s': imbardata %.1f, beccheggio %.1f, rollio %.1f (dentro i limiti del modello; le articolazioni si sommano)"),
		*Label, *ToFString(Part.Name), V.Rotate[2], V.Rotate[0], V.Rotate[1]);
	return true;
}

bool UGeoEntitySubsystem::SetEntitySwitch(const FString& Who, const FString& Switch, int32 Mask, FString& OutMessage)
{
	FString Label;
	FVisual* Visual = FindVisual(Who, Label);
	if (!Visual || !Visual->FileModel.IsValid() || !Visual->FileModel->Rig.IsValid())
	{
		OutMessage = FString::Printf(TEXT("'%s': nessuna entita' a schermo con un modello da file"), *Who);
		return false;
	}
	const GeoWorld::Models::FModelRig& Rig = *Visual->FileModel->Rig;
	for (size_t Index = 0; Index < Rig.Switches.size() && Index < Visual->RigState.Masks.size(); ++Index)
	{
		if (!ToFString(Rig.Switches[Index].Name).Equals(Switch, ESearchCase::IgnoreCase)) { continue; }
		const int32 Count = Rig.Switches[Index].MaskCount();
		Visual->RigState.Masks[Index] = FMath::Clamp(Mask, 0, FMath::Max(0, Count - 1));
		UWorld* World = GetWorld();
		const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
		FVector Camera = FVector::ZeroVector;
		// Senza camera i LOD si guardano dall'origine del modello (da vicino).
		if (!Georeference || !Georeference->GetActiveViewLocation(Camera)) { Camera = Visual->Actor.IsValid() ? Visual->Actor->GetActorLocation() : FVector::ZeroVector; }
		ApplyRig(*Visual, &Camera);
		OutMessage = FString::Printf(TEXT("%s, switch '%s': maschera %d di %d"), *Label, *Switch, Visual->RigState.Masks[Index], Count);
		return true;
	}
	OutMessage = FString::Printf(TEXT("%s: nessuno switch '%s' (geo.Entities.Dof %s per l'elenco)"), *Label, *Switch, *Who);
	return false;
}

bool UGeoEntitySubsystem::AnimateVisual(FVisual& Visual, double Now) const
{
	if (!Visual.FileModel.IsValid() || !Visual.FileModel->Rig.IsValid()) { Visual.Animation = -1; return false; }
	const GeoWorld::Models::FModelRig& Rig = *Visual.FileModel->Rig;
	if (Visual.Animation < 0 || static_cast<size_t>(Visual.Animation) >= Rig.Animations.size()) { Visual.Animation = -1; return false; }
	const double Duration = Rig.Animations[static_cast<size_t>(Visual.Animation)].Duration;
	// In avanti si parte dal primo fotogramma, all'indietro (velocita' negativa) dall'ultimo.
	const bool bBackward = Visual.AnimationSpeed < 0.0;
	double Time = (bBackward ? Duration : 0.0) + (Now - Visual.AnimationStart) * Visual.AnimationSpeed;
	bool bFinished = false;
	if (Visual.bAnimationLoop && Duration > 0.0)
	{
		Time = FMath::Fmod(Time, Duration);
		if (Time < 0.0) { Time += Duration; }
	}
	else if ((!bBackward && Time >= Duration) || (bBackward && Time <= 0.0))
	{
		Time = FMath::Clamp(Time, 0.0, Duration);
		bFinished = true;
	}
	GeoWorld::Models::ApplyAnimation(Rig, Visual.Animation, Time, Visual.RigState);
	if (bFinished) { Visual.Animation = -1; }
	return true;
}

bool UGeoEntitySubsystem::SetEntityAnimation(const FString& Who, const FString& Animation, bool bLoop, double Speed, FString& OutMessage)
{
	FString Label;
	FVisual* Visual = FindVisual(Who, Label);
	if (!Visual || !Visual->FileModel.IsValid() || !Visual->FileModel->Rig.IsValid())
	{
		OutMessage = FString::Printf(TEXT("'%s': nessuna entita' a schermo con un modello da file"), *Who);
		return false;
	}
	const GeoWorld::Models::FModelRig& Rig = *Visual->FileModel->Rig;
	if (Animation.Equals(TEXT("stop"), ESearchCase::IgnoreCase))
	{
		Visual->Animation = -1;
		OutMessage = FString::Printf(TEXT("%s: animazione ferma dov'e'"), *Label);
		return true;
	}
	if (Animation.Equals(TEXT("reset"), ESearchCase::IgnoreCase))
	{
		Visual->Animation = -1;
		Visual->RigState.Poses = GeoWorld::Models::DefaultRigState(Rig).Poses;
		ApplyRig(*Visual, nullptr);
		OutMessage = FString::Printf(TEXT("%s: la posa di riposo"), *Label);
		return true;
	}
	const int32 Found = Rig.FindAnimation(std::string(TCHAR_TO_UTF8(*Animation)));
	if (Found < 0)
	{
		FString Names;
		for (const GeoWorld::Models::FRigAnimation& A : Rig.Animations) { Names += (Names.IsEmpty() ? TEXT("") : TEXT(", ")) + ToFString(A.Name); }
		OutMessage = Rig.Animations.empty()
			? FString::Printf(TEXT("%s: il modello non ha animazioni"), *Label)
			: FString::Printf(TEXT("%s: nessuna animazione '%s' (ci sono: %s)"), *Label, *Animation, *Names);
		return false;
	}
	const double Duration = Rig.Animations[static_cast<size_t>(Found)].Duration;
	Visual->Animation = Found;
	Visual->bAnimationLoop = bLoop;
	Visual->AnimationSpeed = FMath::IsNearlyZero(Speed) ? 1.0 : Speed;
	Visual->AnimationStart = FPlatformTime::Seconds();
	OutMessage = FString::Printf(TEXT("%s: animazione '%s' (%.2f s)%s, velocita' %.2f"), *Label, *ToFString(Rig.Animations[static_cast<size_t>(Found)].Name),
		Duration, bLoop ? TEXT(" in loop") : TEXT(" una volta"), Visual->AnimationSpeed);
	return true;
}

// ============================================================================
//  Chi muove le parti, i cavi, i carichi (docs/modelli-design.md, sezione 14)
// ============================================================================

void UGeoEntitySubsystem::DriveVisual(FVisual& Visual, const FEntityRecord& Record, double Now)
{
	if (!Visual.FileModel.IsValid() || !Visual.FileModel->Rig.IsValid() || Visual.Parts.Num() == 0) { return; }
	const GeoWorld::Models::FModelRig& Rig = *Visual.FileModel->Rig;
	const GeoWorld::Models::FBoundDescriptor& Bound = EntityDescriptorOf(*Visual.FileModel);
	bool bSequences = false;
	for (const GeoWorld::Models::FRigSwitch& Switch : Rig.Switches) { bSequences = bSequences || Switch.bSequence; }
	bool bManual = false;
	for (const GeoWorld::Models::FPartPose& ManualPose : Visual.Drive.Manual) { bManual = bManual || !ManualPose.IsZero(); }

	bool bChanged = false;
	// Senza descrittore, sequenze o pose a mano non c'e' niente da guidare: i DOF restano come sono.
	// Distrutta: le articolazioni si bloccano dove sono.
	const bool bDestroyed = CurrentDamageLook(Record, Now).Level >= GeoWorld::Models::DamageDestroyed;
	if (!bDestroyed && (!Bound.IsEmpty() || bSequences || bManual))
	{
		GeoWorld::Models::FDriveInputs In;
		In.Time = Now;
		const FDrawnPose Pose = Registry.PoseAt(Record, Now);
		// L'avanti del corpo nell'ECEF: la velocita' lungo l'avanti (negativa in retromarcia).
		In.ForwardSpeed = Pose.Velocity.Dot(Pose.Orientation.Rotate(Core::FEcef{ 1.0, 0.0, 0.0 }));
		// r, la velocita' angolare attorno a Z del corpo (in giu'): positiva a destra, come vuole RigDrive.
		In.YawRateDeg = Record.Track.HasState() ? Record.Track.Last().AngularVelocity.Z / Core::DegToRad : 0.0;
		In.bEngineOn = IsEngineOn(Record);
		In.Protocol = &Record.Articulations;
		GeoWorld::Models::DriveRig(Rig, Bound, In, Visual.Drive, Visual.RigState);
		bChanged = true;
	}
	if (Visual.Animation >= 0 && AnimateVisual(Visual, Now)) { bChanged = true; }
	if (!bChanged) { return; }
	// Le sequenze cambiano cosa si vede: serve la camera (quella dell'ultima scelta, al piu' un quarto di secondo fa).
	ApplyRig(Visual, bSequences && bHaveLastCamera ? &LastCamera : nullptr);
	UpdateCables(Visual);
	UpdateStores(Visual);
}

void UGeoEntitySubsystem::BuildCables(AActor* Actor, FVisual& Visual)
{
	Visual.Cables.Reset();
	USceneComponent* ModelRoot = Visual.ModelRoot.Get();
	if (!Actor || !ModelRoot || !Visual.FileModel.IsValid()) { return; }
	const GeoWorld::Models::FBoundDescriptor& Bound = EntityDescriptorOf(*Visual.FileModel);
	if (Bound.Desc.Cables.empty()) { return; }
	if (!CylinderMesh.IsValid())
	{
		CylinderMesh.Reset(LoadObject<UStaticMesh>(nullptr, EntityCylinderPath, nullptr, LOAD_NoWarn | LOAD_Quiet));
		if (!CylinderMesh.IsValid()) { return; }
	}
	if (!BaseMaterial.IsValid())
	{
		BaseMaterial.Reset(LoadObject<UMaterialInterface>(nullptr, EntityMaterialPath, nullptr, LOAD_NoWarn | LOAD_Quiet));
	}
	for (const GeoWorld::Models::FDescCable& Cable : Bound.Desc.Cables)
	{
		// Un materiale per cavo, del suo colore (lo tengono vivo i componenti che lo usano).
		UMaterialInstanceDynamic* Material = nullptr;
		if (BaseMaterial.IsValid())
		{
			Material = UMaterialInstanceDynamic::Create(BaseMaterial.Get(), Actor);
			Material->SetVectorParameterValue(TEXT("Color"), FLinearColor(FColor(Cable.Rgba[0], Cable.Rgba[1], Cable.Rgba[2], Cable.Rgba[3])));
		}
		TArray<TWeakObjectPtr<UStaticMeshComponent>>& Segments = Visual.Cables.AddDefaulted_GetRef();
		for (int32 Index = 0; Index < FMath::Max(1, Cable.Segments); ++Index)
		{
			UStaticMeshComponent* Segment = NewObject<UStaticMeshComponent>(Actor);
			Segment->SetMobility(EComponentMobility::Movable);
			Segment->SetStaticMesh(CylinderMesh.Get());
			Segment->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			if (Material) { Segment->SetMaterial(0, Material); }
			Segment->SetupAttachment(ModelRoot);
			Segment->RegisterComponent();
			Segments.Add(Segment);
		}
	}
	UpdateCables(Visual);
}

void UGeoEntitySubsystem::UpdateCables(FVisual& Visual) const
{
	if (Visual.Cables.Num() == 0 || !Visual.FileModel.IsValid() || !Visual.FileModel->Rig.IsValid()) { return; }
	const GeoWorld::Models::FModelRig& Rig = *Visual.FileModel->Rig;
	const GeoWorld::Models::FBoundDescriptor& Bound = EntityDescriptorOf(*Visual.FileModel);
	for (int32 CableIndex = 0; CableIndex < Visual.Cables.Num() && CableIndex < static_cast<int32>(Bound.Desc.Cables.size()); ++CableIndex)
	{
		// I punti nel sistema della radice, in metri: proprio lo spazio sotto "Modello".
		const std::vector<std::array<double, 3>> Points = GeoWorld::Models::CableToRoot(Rig, Visual.RigState, Bound, static_cast<size_t>(CableIndex));
		const double Diameter = 2.0 * Bound.Desc.Cables[static_cast<size_t>(CableIndex)].Radius;
		const TArray<TWeakObjectPtr<UStaticMeshComponent>>& Segments = Visual.Cables[CableIndex];
		for (int32 Index = 0; Index < Segments.Num(); ++Index)
		{
			UStaticMeshComponent* Segment = Segments[Index].Get();
			if (!Segment) { continue; }
			if (static_cast<size_t>(Index) + 1 >= Points.size()) { Segment->SetVisibility(false); continue; }
			const std::array<double, 3>& P = Points[static_cast<size_t>(Index)];
			const std::array<double, 3>& Q = Points[static_cast<size_t>(Index) + 1];
			const FVector A(P[0], P[1], P[2]), B(Q[0], Q[1], Q[2]);
			const FVector Along = B - A;
			const double Length = Along.Size();
			// Il cilindro del motore e' lungo Z, centrato, di 100 unita' di Unreal (1 m): sotto "Modello" si e' in metri,
			// quindi la sua scala e' la misura voluta in metri per UuToMeters.
			const FQuat Rotation = Length > 1e-6 ? FQuat::FindBetweenNormals(FVector::UpVector, Along / Length) : FQuat::Identity;
			Segment->SetRelativeTransform(FTransform(Rotation, (A + B) * 0.5, FVector(Diameter, Diameter, Length) * Units::UuToMeters));
		}
	}
}

void UGeoEntitySubsystem::SyncStores(AActor* Actor, FVisual& Visual, const FEntityRecord& Record)
{
	USceneComponent* ModelRoot = Visual.ModelRoot.Get();
	if (!Actor || !ModelRoot || !Visual.FileModel.IsValid() || !Visual.FileModel->Rig.IsValid()) { return; }
	const GeoWorld::Models::FBoundDescriptor& Bound = EntityDescriptorOf(*Visual.FileModel);

	// Quelli voluti: dei protocolli, con sopra quelli dei comandi (stessa stazione: vince il comando; tipo 0: stazione vuota).
	TArray<FAttachedStore> Wanted;
	for (const FAttachedStore& Store : Record.Stores) { Wanted.Add(Store); }
	if (const TArray<FAttachedStore>* Commanded = CommandedStores.Find(Record.Key))
	{
		for (const FAttachedStore& Store : *Commanded)
		{
			Wanted.RemoveAll([&Store](const FAttachedStore& Other) { return Other.Station == Store.Station; });
			Wanted.Add(Store);
		}
	}
	Wanted.RemoveAll([](const FAttachedStore& Store) { return Store.Kind.Kind == 0; });

	// Via quelli che non ci sono piu' (prima i componenti, poi la loro radice).
	for (int32 Index = Visual.Stores.Num() - 1; Index >= 0; --Index)
	{
		const FVisual::FStoreVisual& Have = Visual.Stores[Index];
		const bool bWanted = Wanted.ContainsByPredicate([&Have](const FAttachedStore& Store) { return Store.Station == Have.Station && Store.Kind == Have.Kind; });
		if (bWanted) { continue; }
		for (const TWeakObjectPtr<USceneComponent>& Component : Have.Components) { if (Component.IsValid()) { Component->DestroyComponent(); } }
		if (Have.Root.IsValid()) { Have.Root->DestroyComponent(); }
		Visual.Stores.RemoveAt(Index);
	}

	for (const FAttachedStore& Store : Wanted)
	{
		FVisual::FStoreVisual* Existing = Visual.Stores.FindByPredicate([&Store](const FVisual::FStoreVisual& Have) { return Have.Station == Store.Station && Have.Kind == Store.Kind; });
		if (!Existing)
		{
			FVisual::FStoreVisual& Added = Visual.Stores.AddDefaulted_GetRef();
			Added.Station = Store.Station;
			Added.Kind = Store.Kind;
			for (size_t Point = 0; Point < Bound.Desc.AttachPoints.size(); ++Point)
			{
				if (Bound.Desc.AttachPoints[Point].Station == Store.Station) { Added.AttachPoint = static_cast<int32>(Point); break; }
			}
			if (Added.AttachPoint < 0)
			{
				const FString Problem = FString::Printf(TEXT("%s: nessun punto di attacco per la stazione %u (attach_points nel descrittore): il carico non si vede"),
					*Visual.FileModel->Path, Store.Station);
				if (!ReportedProblems.Contains(Problem))
				{
					ReportedProblems.Add(Problem);
					UE_LOG(LogGeoWorld, Warning, TEXT("[GeoEntities] %s"), *Problem);
				}
			}
			// Il modello del carico dalla tabella, come per un'entita' (un missile ha la sua regola).
			const FModelMatch Match = Models.Find(Store.Kind);
			const FModelSpec* Spec = Match.Rule ? &Match.Rule->Model : nullptr;
			if (Spec && Spec->IsFile() && Library.IsValid())
			{
				const FString Path = Library->ResolvePath(ToFString(Spec->File));
				Added.FileModel = Library->Request(Path, Spec->FileOptions, Path + TEXT("|") + ToFString(Spec->Text));
			}
			Existing = &Added;
		}
		if (Existing->bBuilt || Existing->AttachPoint < 0) { continue; }
		// Il suo modello si sta leggendo: alla prossima scelta.
		if (Existing->FileModel.IsValid() && Existing->FileModel->State == EGeoModelState::Loading) { continue; }

		USceneComponent* StoreRoot = NewObject<USceneComponent>(Actor);
		StoreRoot->SetMobility(EComponentMobility::Movable);
		StoreRoot->SetupAttachment(ModelRoot);
		StoreRoot->RegisterComponent();
		Existing->Root = StoreRoot;
		Existing->bBuilt = true;
		// Sotto la radice del carico si e' in metri (come sotto "Modello"): le mesh in unita' di Unreal scalano di UuToMeters.
		const auto AddMesh = [&](UStaticMesh* Mesh, const FTransform& Transform)
		{
			UStaticMeshComponent* Component = NewObject<UStaticMeshComponent>(Actor);
			Component->SetMobility(EComponentMobility::Movable);
			Component->SetStaticMesh(Mesh);
			Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Component->SetupAttachment(StoreRoot);
			Component->SetRelativeTransform(Transform);
			Component->RegisterComponent();
			Existing->Components.Add(Component);
			return Component;
		};
		const FModelMatch Match = Models.Find(Store.Kind);
		const FModelSpec* Spec = Match.Rule ? &Match.Rule->Model : nullptr;
		if (Existing->FileModel.IsValid() && Existing->FileModel->State == EGeoModelState::Ready && Existing->FileModel->Rig.IsValid())
		{
			// Le parti a riposo, il LOD piu' dettagliato: un carico non si articola.
			const GeoWorld::Models::FModelRig& StoreRig = *Existing->FileModel->Rig;
			const GeoWorld::Models::FRigState Rest = GeoWorld::Models::DefaultRigState(StoreRig);
			const double Near[3] = { 0.0, 0.0, 0.0 };
			for (int32 Index = 0; Index < static_cast<int32>(StoreRig.Parts.size()); ++Index)
			{
				UStaticMesh* Mesh = Existing->FileModel->PartMeshes.IsValidIndex(Index) ? Existing->FileModel->PartMeshes[Index].Get() : nullptr;
				if (!Mesh || !GeoWorld::Models::IsPartVisible(StoreRig, StoreRig.Parts[static_cast<size_t>(Index)], Rest, Near)) { continue; }
				AddMesh(Mesh, AffineToTransform(GeoWorld::Models::PartToRoot(StoreRig, Rest, Index)));
			}
		}
		else if (Spec && Spec->IsAsset())
		{
			const FString Path = ToFString(Spec->Asset);
			TStrongObjectPtr<UStaticMesh>* Cached = AssetMeshes.Find(Path);
			if (!Cached)
			{
				Cached = &AssetMeshes.Add(Path, TStrongObjectPtr<UStaticMesh>(LoadObject<UStaticMesh>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet)));
				if (!Cached->IsValid()) { MissingAssets.AddUnique(Path); }
			}
			if (Cached->IsValid()) { AddMesh(Cached->Get(), FTransform(FQuat::Identity, FVector::ZeroVector, FVector(Units::UuToMeters))); }
		}
		else if (CubeMesh.IsValid())
		{
			const std::vector<FBoxPart> Parts = Spec && !Spec->IsAsset() && !Spec->IsFile() ? Spec->Parts : DefaultShape(Store.Kind);
			UMaterialInterface* Material = MaterialFor(Record.Force, false);
			for (const FBoxPart& Part : Parts)
			{
				UStaticMeshComponent* Box = AddMesh(CubeMesh.Get(), FTransform(FQuat::Identity, FVector(Part.CenterX, Part.CenterY, Part.CenterZ),
					FVector(Part.SizeX, Part.SizeY, Part.SizeZ) * Units::UuToMeters));
				if (Material) { Box->SetMaterial(0, Material); }
			}
		}
	}
	UpdateStores(Visual);
}

void UGeoEntitySubsystem::UpdateStores(FVisual& Visual) const
{
	if (Visual.Stores.Num() == 0 || !Visual.FileModel.IsValid() || !Visual.FileModel->Rig.IsValid()) { return; }
	const GeoWorld::Models::FModelRig& Rig = *Visual.FileModel->Rig;
	const GeoWorld::Models::FBoundDescriptor& Bound = EntityDescriptorOf(*Visual.FileModel);
	for (const FVisual::FStoreVisual& Store : Visual.Stores)
	{
		// Il punto di attacco segue la sua parte (un pilone su un'ala che si muove).
		USceneComponent* StoreRoot = Store.Root.Get();
		if (!StoreRoot || Store.AttachPoint < 0) { continue; }
		StoreRoot->SetRelativeTransform(AffineToTransform(GeoWorld::Models::AttachPointToRoot(Rig, Visual.RigState, Bound, static_cast<size_t>(Store.AttachPoint))));
	}
}

bool UGeoEntitySubsystem::SetEntityArticulation(const FString& Who, const FString& What, const TArray<double>& Values, FString& OutMessage)
{
	using namespace GeoWorld::Models;
	FString Label;
	FVisual* Visual = FindVisual(Who, Label);
	if (!Visual || !Visual->FileModel.IsValid() || !Visual->FileModel->Rig.IsValid())
	{
		OutMessage = FString::Printf(TEXT("'%s': nessuna entita' a schermo con un modello da file"), *Who);
		return false;
	}
	const FModelRig& Rig = *Visual->FileModel->Rig;
	const FBoundDescriptor& Bound = EntityDescriptorOf(*Visual->FileModel);
	FRigDrive& Drive = Visual->Drive;
	const double Now = FPlatformTime::Seconds();
	if (!Drive.bInitialized || Drive.Manual.size() != Rig.Parts.size()) { InitDrive(Rig, Bound, Drive, Now); }
	const FString Wanted = What.TrimStartAndEnd();

	if (Wanted.Equals(TEXT("reset"), ESearchCase::IgnoreCase))
	{
		Drive.Commanded.clear();
		Drive.RateTotals.clear();
		for (FPartPose& Pose : Drive.Manual) { Pose = FPartPose{}; }
		// Subito: senza descrittore nessuno guida piu' il rig a ogni frame, e resterebbe l'ultima posa.
		for (size_t Index = 0; Index < Rig.Parts.size() && Index < Visual->RigState.Dofs.size() && Index < Drive.DofBase.size(); ++Index)
		{
			if (Rig.Parts[Index].Kind == EPartKind::Dof) { Visual->RigState.Dofs[Index] = ClampDof(Rig.Parts[Index].Dof, Drive.DofBase[Index]); }
			if (Index < Visual->RigState.Extra.size()) { Visual->RigState.Extra[Index] = FPartPose{}; }
		}
		ApplyRig(*Visual, nullptr);
		UpdateCables(*Visual);
		UpdateStores(*Visual);
		OutMessage = FString::Printf(TEXT("%s: tolte le articolazioni date a mano (restano quelle dei protocolli e delle regole)"), *Label);
		return true;
	}
	if (Values.Num() == 0)
	{
		OutMessage = TEXT("manca il valore (gradi, o metri per x, y, z)");
		return false;
	}
	const auto CountMatches = [&Bound](EArticulationSource Source, uint32 Id, EMotion Motion)
	{
		int32 Count = 0;
		for (size_t Index = 0; Index < Bound.Desc.Articulations.size(); ++Index)
		{
			const FDescArticulation& A = Bound.Desc.Articulations[Index];
			if (A.Source == Source && A.Id == Id && (A.bAnyMotion || A.Motion == Motion) && Bound.ArticulationPart[Index] >= 0) { ++Count; }
		}
		return Count;
	};
	const FString NoMatch = TEXT(" (ma nessuna articolazione del descrittore risponde: geo.Entities.Dof per l'elenco)");

	if (Wanted.StartsWith(TEXT("dis:"), ESearchCase::IgnoreCase))
	{
		const FString Number = Wanted.Mid(4);
		const uint64 Type = Number.IsNumeric() ? FCString::Strtoui64(*Number, nullptr, 10) : 0;
		FArticulationValue Value;
		Value.Source = EArticulationSource::Dis;
		Value.Id = static_cast<uint32_t>(Type & ~uint64(31));
		const uint32 Metric = static_cast<uint32>(Type & 31u);
		if (Type == 0 || Type > 0xFFFFFFFFull || !DisMetricToMotion(Metric, Value.Motion, Value.bRate))
		{
			OutMessage = FString::Printf(TEXT("'%s': serve il tipo di parametro di DIS, classe + metrica (4096 + 11 = 4107: azimut della torretta)"), *Wanted);
			return false;
		}
		Value.Value = Values[0];
		SetCommanded(Drive, Value);
		const FString ClassName = ToFString(DisPartClassName(Value.Id));
		OutMessage = FString::Printf(TEXT("%s: DIS %u%s, %s%s = %.2f%s"), *Label, Value.Id,
			ClassName.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (%s)"), *ClassName), *ToFString(MotionName(Value.Motion)),
			Value.bRate ? TEXT(" al secondo") : TEXT(""), Value.Value,
			CountMatches(EArticulationSource::Dis, Value.Id, Value.Motion) > 0 ? TEXT("") : *NoMatch);
		return true;
	}
	if (Wanted.StartsWith(TEXT("cigi:"), ESearchCase::IgnoreCase))
	{
		const FString Number = Wanted.Mid(5);
		if (!Number.IsNumeric())
		{
			OutMessage = FString::Printf(TEXT("'%s': serve l'id della parte di CIGI (cigi:2)"), *Wanted);
			return false;
		}
		const uint32 Id = static_cast<uint32>(FCString::Atoi(*Number));
		for (int32 Index = 0; Index < Values.Num() && Index < MotionCount; ++Index)
		{
			FArticulationValue Value;
			Value.Source = EArticulationSource::Cigi;
			Value.Id = Id;
			Value.Motion = EntityMotionAt(Index);
			Value.Value = Values[Index];
			SetCommanded(Drive, Value);
		}
		OutMessage = FString::Printf(TEXT("%s: CIGI parte %u, %d valori (imbardata, beccheggio, rollio, x, y, z)%s"), *Label, Id,
			FMath::Min(Values.Num(), MotionCount), CountMatches(EArticulationSource::Cigi, Id, EMotion::Yaw) > 0 ? TEXT("") : *NoMatch);
		return true;
	}
	const std::string Name(TCHAR_TO_UTF8(*Wanted));
	for (const FDescArticulation& A : Bound.Desc.Articulations)
	{
		if (A.Source != EArticulationSource::Name || LowerCaseCopy(A.Name) != LowerCaseCopy(Name)) { continue; }
		// Un asse solo: il primo valore; tutti gli assi: nell'ordine imbardata, beccheggio, rollio, x, y, z.
		const int32 Count = A.bAnyMotion ? FMath::Min(Values.Num(), MotionCount) : 1;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			FArticulationValue Value;
			Value.Source = EArticulationSource::Name;
			Value.Name = A.Name;
			Value.Motion = A.bAnyMotion ? EntityMotionAt(Index) : A.Motion;
			Value.Value = Values[Index];
			SetCommanded(Drive, Value);
		}
		OutMessage = FString::Printf(TEXT("%s: articolazione '%s' = %.2f%s"), *Label, *ToFString(A.Name), Values[0],
			A.bAnyMotion ? TEXT(" (e gli altri assi, se dati)") : TEXT(""));
		return true;
	}
	const int32 Part = FindPartByName(Rig, Name);
	if (Part > 0 && static_cast<size_t>(Part) < Drive.Manual.size())
	{
		FPartPose& Pose = Drive.Manual[static_cast<size_t>(Part)];
		for (int32 Index = 0; Index < Values.Num() && Index < MotionCount; ++Index) { Pose.Value[Index] = Values[Index]; }
		const FRigPart& RigPart = Rig.Parts[static_cast<size_t>(Part)];
		const bool bMoves = RigPart.Kind == EPartKind::Dof || RigPart.bArticulated;
		OutMessage = FString::Printf(TEXT("%s, parte '%s': imbardata %.1f, beccheggio %.1f, rollio %.1f, x %.2f, y %.2f, z %.2f%s"), *Label,
			*ToFString(RigPart.Name), Pose.Value[0], Pose.Value[1], Pose.Value[2], Pose.Value[3], Pose.Value[4], Pose.Value[5],
			bMoves ? TEXT("") : TEXT(" (la parte e' fusa con la madre: nominala nel descrittore perche' si muova da sola)"));
		return true;
	}
	FString Names;
	for (const FDescArticulation& A : Bound.Desc.Articulations)
	{
		if (A.Source == EArticulationSource::Name) { Names += (Names.IsEmpty() ? TEXT("") : TEXT(", ")) + ToFString(A.Name); }
	}
	OutMessage = FString::Printf(TEXT("%s: '%s' non e' dis:<tipo>, cigi:<id>, un'articolazione del descrittore%s ne' una parte (geo.Entities.Dof %s per l'elenco)"),
		*Label, *Wanted, Names.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (%s)"), *Names), *Who);
	return false;
}

bool UGeoEntitySubsystem::PlayEntityCurve(const FString& Who, const FString& Curve, bool bReverse, bool bStop, double Speed, FString& OutMessage)
{
	using namespace GeoWorld::Models;
	FString Label;
	FVisual* Visual = FindVisual(Who, Label);
	if (!Visual || !Visual->FileModel.IsValid() || !Visual->FileModel->Rig.IsValid())
	{
		OutMessage = FString::Printf(TEXT("'%s': nessuna entita' a schermo con un modello da file"), *Who);
		return false;
	}
	const FModelRig& Rig = *Visual->FileModel->Rig;
	const FBoundDescriptor& Bound = EntityDescriptorOf(*Visual->FileModel);
	if (Bound.Desc.Curves.empty())
	{
		OutMessage = FString::Printf(TEXT("%s: il descrittore del modello non ha curve (\"curves\": docs/modelli-design.md, sezione 14)"), *Label);
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (!Visual->Drive.bInitialized || Visual->Drive.Curves.size() != Bound.Desc.Curves.size()) { InitDrive(Rig, Bound, Visual->Drive, Now); }
	const std::string Name(TCHAR_TO_UTF8(*Curve.TrimStartAndEnd()));
	const bool bFound = bStop ? StopCurve(Bound, Visual->Drive, Name, Now) : PlayCurve(Bound, Visual->Drive, Name, bReverse, Now, Speed);
	if (!bFound)
	{
		FString Names;
		for (const FDescCurve& C : Bound.Desc.Curves) { Names += (Names.IsEmpty() ? TEXT("") : TEXT(", ")) + ToFString(C.Name); }
		OutMessage = FString::Printf(TEXT("%s: nessuna curva '%s' (ci sono: %s)"), *Label, *Curve, *Names);
		return false;
	}
	for (const FDescCurve& C : Bound.Desc.Curves)
	{
		if (LowerCaseCopy(C.Name) != LowerCaseCopy(Name)) { continue; }
		const double Rate = Speed > 0.0 ? Speed : 1.0;
		OutMessage = bStop ? FString::Printf(TEXT("%s: curva '%s' ferma dov'e'"), *Label, *ToFString(C.Name))
			: FString::Printf(TEXT("%s: curva '%s' %s, %.1f s"), *Label, *ToFString(C.Name), bReverse ? TEXT("all'indietro") : TEXT("in avanti"),
				C.Curve.Duration() / Rate);
		break;
	}
	return true;
}

bool UGeoEntitySubsystem::SetEntityStore(const FString& Who, int32 Station, const FString& KindText, FString& OutMessage)
{
	FString Label;
	FVisual* Visual = FindVisual(Who, Label);
	if (!Visual)
	{
		OutMessage = FString::Printf(TEXT("'%s': nessuna entita' a schermo con questo nome"), *Who);
		return false;
	}
	FEntityKey Key;
	bool bKey = false;
	for (const TPair<FEntityKey, FVisual>& Pair : Visuals)
	{
		if (&Pair.Value == Visual) { Key = Pair.Key; bKey = true; break; }
	}
	if (!bKey) { return false; }
	const FString Text = KindText.TrimStartAndEnd();
	if (Text.Equals(TEXT("reset"), ESearchCase::IgnoreCase))
	{
		CommandedStores.Remove(Key);
		OutMessage = FString::Printf(TEXT("%s: i carichi tornano quelli dei protocolli"), *Label);
	}
	else
	{
		// Tutto 0: la stazione vuota (anche se un protocollo ci mette qualcosa).
		FEntityKind Kind;
		const bool bEmpty = Text.IsEmpty() || Text.Equals(TEXT("none"), ESearchCase::IgnoreCase) || Text.Equals(TEXT("vuota"), ESearchCase::IgnoreCase);
		if (!bEmpty && !EntityParseKind(Text, Kind))
		{
			OutMessage = FString::Printf(TEXT("'%s': serve un tipo di DIS (2.1.225.1.1: tipo.dominio.paese.categoria...), 'none' per vuotare la stazione, 'reset'"), *Text);
			return false;
		}
		if (Station < 1)
		{
			OutMessage = TEXT("la stazione e' un numero da 1 in su (come i parametri \"attached part\" di DIS)");
			return false;
		}
		TArray<FAttachedStore>& List = CommandedStores.FindOrAdd(Key);
		List.RemoveAll([Station](const FAttachedStore& Store) { return Store.Station == static_cast<uint32_t>(Station); });
		FAttachedStore Store;
		Store.Station = static_cast<uint32_t>(Station);
		Store.Kind = Kind;
		List.Add(Store);
		if (bEmpty)
		{
			OutMessage = FString::Printf(TEXT("%s: stazione %d vuota"), *Label, Station);
		}
		else
		{
			const FModelMatch Match = Models.Find(Kind);
			OutMessage = FString::Printf(TEXT("%s: stazione %d, %s -> %s"), *Label, Station, *ToFString(Kind.Text()),
				Match.Rule ? *ToFString(Match.Rule->Model.Text) : TEXT("la forma di serie"));
		}
	}
	// Si vede solo con un modello da file che ha un punto di attacco per quella stazione.
	bool bPoint = false;
	if (Visual->FileModel.IsValid())
	{
		for (const GeoWorld::Models::FDescAttachPoint& Point : EntityDescriptorOf(*Visual->FileModel).Desc.AttachPoints)
		{
			bPoint = bPoint || Point.Station == static_cast<uint32_t>(Station);
		}
	}
	if (!Text.Equals(TEXT("reset"), ESearchCase::IgnoreCase) && !bPoint)
	{
		OutMessage += FString::Printf(TEXT(" (ma il modello non ha un punto di attacco per la stazione %d: non si vede; attach_points nel descrittore)"), Station);
	}
	const FEntityRecord* Record = Registry.Find(Key);
	if (Record && Visual->Actor.IsValid()) { SyncStores(Visual->Actor.Get(), *Visual, *Record); }
	return true;
}

void UGeoEntitySubsystem::DescribeDescriptor(const GeoWorld::Models::FModelRig& Rig, const GeoWorld::Models::FBoundDescriptor& Bound,
	const FString& Source, const FVisual* Visual, TArray<FString>& OutLines)
{
	using namespace GeoWorld::Models;
	const FModelDescriptor& D = Bound.Desc;
	OutLines.Add(FString::Printf(TEXT("  descrittore: %s%s"), Source.IsEmpty() ? TEXT("nessuno") : *Source,
		D.bAutomatic ? TEXT(" (automatico, dai nomi delle parti: un aiuto, non una garanzia)") : TEXT("")));
	const auto PartName = [&Rig](const std::vector<int32_t>& Parts, size_t Index) -> FString
	{
		const int32_t Part = Index < Parts.size() ? Parts[Index] : -1;
		return Part >= 0 && static_cast<size_t>(Part) < Rig.Parts.size() ? ToFString(Rig.Parts[static_cast<size_t>(Part)].Name) : FString(TEXT("(manca)"));
	};
	for (size_t Index = 0; Index < D.Articulations.size(); ++Index)
	{
		const FDescArticulation& A = D.Articulations[Index];
		FString From;
		if (A.Source == EArticulationSource::Dis)
		{
			const FString ClassName = ToFString(DisPartClassName(A.Id));
			From = ClassName.IsEmpty() ? FString::Printf(TEXT("DIS %u"), A.Id) : FString::Printf(TEXT("DIS %u (%s)"), A.Id, *ClassName);
		}
		else if (A.Source == EArticulationSource::Cigi) { From = FString::Printf(TEXT("CIGI %u"), A.Id); }
		else { From = FString::Printf(TEXT("'%s'"), *ToFString(A.Name)); }
		OutLines.Add(FString::Printf(TEXT("  articolazione %s -> parte '%s', %s"), *From, *PartName(Bound.ArticulationPart, Index),
			A.bAnyMotion ? TEXT("gli assi che arrivano") : *ToFString(MotionName(A.Motion))));
	}
	for (size_t Index = 0; Index < D.Procedural.size(); ++Index)
	{
		const FDescProcedural& P = D.Procedural[Index];
		const TCHAR* When = P.When == EProceduralWhen::Engine ? TEXT("con il motore acceso") : P.When == EProceduralWhen::Moving ? TEXT("quando si muove") : TEXT("sempre");
		FString What;
		if (P.Type == EProceduralType::Rotor)
		{
			What = FString::Printf(TEXT("rotore, %.0f giri/min"), P.Rpm);
			if (Visual && Index < Visual->Drive.ProceduralRpm.size()) { What += FString::Printf(TEXT(" (adesso %.0f)"), Visual->Drive.ProceduralRpm[Index]); }
		}
		else if (P.Type == EProceduralType::Wheel) { What = FString::Printf(TEXT("ruota, raggio %.2f m"), P.Radius); }
		else { What = FString::Printf(TEXT("sterzo, passo %.2f m, al piu' %.0f gradi"), P.Wheelbase, P.MaxAngle); }
		OutLines.Add(FString::Printf(TEXT("  regola su '%s': %s, %s, %s"), *PartName(Bound.ProceduralPart, Index), *What, *ToFString(MotionName(P.Motion)), When));
	}
	for (size_t Index = 0; Index < D.Curves.size(); ++Index)
	{
		const FDescCurve& C = D.Curves[Index];
		const bool bPlaying = Visual && Index < Visual->Drive.Curves.size() && Visual->Drive.Curves[Index].bActive;
		OutLines.Add(FString::Printf(TEXT("  curva '%s' su '%s': %s, %.1f s%s (geo.Entities.Curve)"), *ToFString(C.Name), *PartName(Bound.CurvePart, Index),
			*ToFString(MotionName(C.Motion)), C.Curve.Duration(), bPlaying ? TEXT(", gira") : TEXT("")));
	}
	for (size_t Index = 0; Index < D.Sequences.size(); ++Index)
	{
		const FDescSequence& S = D.Sequences[Index];
		const bool bFound = Index < Bound.SequenceSwitch.size() && Bound.SequenceSwitch[Index] >= 0;
		OutLines.Add(FString::Printf(TEXT("  sequenza '%s': %s%s"), *ToFString(S.Name), S.bEnabled ? TEXT("accesa") : TEXT("spenta"),
			bFound ? TEXT("") : TEXT(" (non c'e' nel modello)")));
	}
	for (size_t Index = 0; Index < D.AttachPoints.size(); ++Index)
	{
		const FDescAttachPoint& A = D.AttachPoints[Index];
		FString Carried;
		for (int32 StoreIndex = 0; Visual && StoreIndex < Visual->Stores.Num(); ++StoreIndex)
		{
			const FVisual::FStoreVisual& Store = Visual->Stores[StoreIndex];
			if (Store.AttachPoint == static_cast<int32>(Index)) { Carried = FString::Printf(TEXT(", porta %s%s"), *ToFString(Store.Kind.Text()), Store.bBuilt ? TEXT("") : TEXT(" (in lettura)")); }
		}
		OutLines.Add(FString::Printf(TEXT("  attacco '%s': stazione %u, parte '%s'%s"), *ToFString(A.Name), A.Station, *PartName(Bound.AttachPart, Index), *Carried));
	}
	for (size_t Index = 0; Index < D.Cables.size(); ++Index)
	{
		const FDescCable& C = D.Cables[Index];
		const double Length = Index < Bound.CableLength.size() ? Bound.CableLength[Index] : 0.0;
		OutLines.Add(FString::Printf(TEXT("  cavo '%s': da '%s' a '%s', lungo %.1f m, %d segmenti"), *ToFString(C.Name), *ToFString(C.From.Part),
			*ToFString(C.To.Part), Length, C.Segments));
	}
	for (const std::string& Warning : Bound.Warnings) { OutLines.Add(TEXT("  avviso del descrittore: ") + ToFString(Warning)); }
	if (!Visual) { return; }
	// Le parti che si muovono attorno al perno (non i DOF): il moto di adesso.
	for (size_t Index = 0; Index < Rig.Parts.size() && Index < Visual->RigState.Extra.size(); ++Index)
	{
		const FPartPose& Moved = Visual->RigState.Extra[Index];
		if (Moved.IsZero()) { continue; }
		OutLines.Add(FString::Printf(TEXT("  parte '%s': imbardata %.1f, beccheggio %.1f, rollio %.1f, x %.2f, y %.2f, z %.2f"),
			*ToFString(Rig.Parts[Index].Name), Moved.Value[0], Moved.Value[1], Moved.Value[2], Moved.Value[3], Moved.Value[4], Moved.Value[5]));
	}
	for (const FArticulationValue& V : Visual->Drive.Commanded)
	{
		const FString Key = V.Source == EArticulationSource::Name ? FString::Printf(TEXT("'%s'"), *ToFString(V.Name))
			: FString::Printf(TEXT("%s %u"), *ToFString(ArticulationSourceName(V.Source)), V.Id);
		OutLines.Add(FString::Printf(TEXT("  a mano: %s %s = %.2f%s"), *Key, *ToFString(MotionName(V.Motion)), V.Value, V.bRate ? TEXT(" al secondo") : TEXT("")));
	}
}

// ============================================================================
//  La termica (docs/modelli-design.md, sezione 15)
// ============================================================================

bool UGeoEntitySubsystem::IsEngineOn(const FEntityRecord& Record) const
{
	// Distrutta: il motore e' spento (anche se il protocollo dice il contrario).
	if (CurrentDamageLook(Record, FPlatformTime::Seconds()).Level >= GeoWorld::Models::DamageDestroyed) { return false; }
	if (const bool* Commanded = CommandedEngine.Find(Record.Key)) { return *Commanded; }
	return Record.Appearance.bEngineOn;
}

bool UGeoEntitySubsystem::FindRecordKey(const FString& Who, FEntityKey& OutKey, FString& OutLabel) const
{
	const FString Wanted = Who.TrimStartAndEnd();
	const bool bNumber = Wanted.IsNumeric();
	const uint64 Number = bNumber ? FCString::Strtoui64(*Wanted, nullptr, 10) : 0;
	bool bFound = false;
	double BestDistance = 0.0;
	Registry.ForEach([&](const FEntityRecord& Record)
	{
		const FString Label = Record.Label.empty() ? FString::Printf(TEXT("#%llu"), Record.Key.Native) : ToFString(Record.Label);
		if (bNumber ? Record.Key.Native != Number : !Label.Equals(Wanted, ESearchCase::IgnoreCase)) { return; }
		// Con lo stesso nome, la piu' vicina alla camera.
		const double* Distance = Distances.Find(Record.Key);
		const double D = Distance ? *Distance : 1.0e30;
		if (!bFound || D < BestDistance) { bFound = true; BestDistance = D; OutKey = Record.Key; OutLabel = Label; }
	});
	return bFound;
}

TSharedPtr<const GeoWorld::Models::FThermalModel, ESPMode::ThreadSafe> UGeoEntitySubsystem::ThermalModelFor(const FEntityRecord& Record,
	const FVisual* Visual, double ExtentM)
{
	if (Visual && Visual->FileModel.IsValid() && Visual->FileModel->Thermal.IsValid()) { return Visual->FileModel->Thermal; }
	// Di serie: per tipo, dominio e grandezza (a 25 cm), uno per tutte le entita' uguali.
	const uint64 Size = static_cast<uint64>(FMath::RoundToInt(FMath::Clamp(ExtentM, 0.0, 10000.0) * 4.0));
	const uint64 CacheKey = (static_cast<uint64>(Record.Kind.Kind) << 40) | (static_cast<uint64>(Record.Kind.Domain) << 32) | Size;
	if (const TSharedPtr<const GeoWorld::Models::FThermalModel, ESPMode::ThreadSafe>* Found = DefaultThermalModels.Find(CacheKey)) { return *Found; }
	TSharedPtr<const GeoWorld::Models::FThermalModel, ESPMode::ThreadSafe> Made = MakeShared<const GeoWorld::Models::FThermalModel, ESPMode::ThreadSafe>(
		GeoWorld::Models::DefaultThermalModel(Record.Kind.Kind, Record.Kind.Domain, ExtentM));
	DefaultThermalModels.Add(CacheKey, Made);
	return Made;
}

void UGeoEntitySubsystem::UpdateThermal(double Now)
{
	if (Now < NextThermal) { return; }
	NextThermal = Now + EntityThermalPeriodS;
	const double ZeroC = GeoWorld::Models::ThermalConstants::ZeroCelsiusK;
	UWorld* World = GetWorld();
	const UGeoWeatherSubsystem* Weather = World ? World->GetSubsystem<UGeoWeatherSubsystem>() : nullptr;
	const UGeoSkySubsystem* Sky = World ? World->GetSubsystem<UGeoSkySubsystem>() : nullptr;

	// Il sole e le nuvole sono gli stessi per tutte (il sole si sposta di un grado ogni 110 km). Senza cielo, un sole a 45 gradi.
	double SunAltitudeDeg = 45.0;
	if (Sky && Sky->IsEnabled() && Sky->GetState().bValid) { SunAltitudeDeg = Sky->GetState().Bodies.SunTrue.AltitudeDeg; }
	double Cover = 0.0;
	double SeaLevelC = 15.0;
	if (Weather)
	{
		if (Weather->AreCloudsEnabled()) { Cover = Weather->GetCloudSettings().Cover; }
		// Dove piove il cielo e' coperto: tanto quanto il suolo sotto la pioggia.
		const GeoWorld::Weather::FPrecipitationSettings& Rain = Weather->GetPrecipitationSettings();
		if (Rain.RateMmH > 0.0 && Rain.Coverage > 0.0) { Cover = FMath::Max(Cover, FMath::Min(1.0, Rain.Coverage)); }
		SeaLevelC = Rain.SeaLevelTemperatureC;
	}

	Registry.ForEach([&](const FEntityRecord& Record)
	{
		const FDrawnPose Pose = Registry.PoseAt(Record, Now);
		const Core::FGeodetic Where = Core::EcefToGeodetic(Pose.Position);
		const double LatDeg = Where.LatRad / Core::DegToRad, LonDeg = Where.LonRad / Core::DegToRad;
		// L'aria va con la quota sul MARE (si toglie il geoide), come la pioggia e la neve.
		const double SeaLevelM = Where.HeightM - UndulationAt(Where);
		GeoWorld::Models::FThermalEnvironment Env;
		Env.AirK = (Weather ? Weather->GetPrecipitationField().TemperatureAt(SeaLevelM) : 15.0 - 6.5 * SeaLevelM / 1000.0) + ZeroC;
		// Il mare: un paio di gradi sotto l'aria al livello del mare, mai sotto i 2 gradi.
		Env.WaterK = FMath::Max(SeaLevelC - 2.0, 2.0) + ZeroC;
		Env.SunAltitudeDeg = SunAltitudeDeg;
		Env.CloudCover = Cover;

		// Il vento: nel punto per chi ha un attore (costa il terreno sotto), quello di riferimento per le altre.
		FVisual* Visual = Visuals.Find(Record.Key);
		double WindNorth = 0.0, WindEast = 0.0, WindUp = 0.0;
		if (Weather && Visual)
		{
			const GeoWorld::Weather::FWindSample Wind = Weather->SampleWind(LatDeg, LonDeg, Where.HeightM);
			WindNorth = Wind.MeanNorth;
			WindEast = Wind.MeanEast;
			WindUp = Wind.MeanUp;
		}
		else if (Weather)
		{
			const GeoWorld::Weather::FWind Reference = Weather->GetReferenceWind();
			Reference.Toward(WindNorth, WindEast);
			WindNorth *= Reference.SpeedMs;
			WindEast *= Reference.SpeedMs;
		}
		const Core::FEcef Ned = EcefToNed(Where.LatRad, Where.LonRad, Pose.Velocity);
		GeoWorld::Models::FThermalInputs In;
		In.GroundSpeed = FMath::Sqrt(Ned.X * Ned.X + Ned.Y * Ned.Y);
		In.AirSpeed = FVector(Ned.X - WindNorth, Ned.Y - WindEast, -Ned.Z - WindUp).Size();
		In.bEngineOn = IsEngineOn(Record);
		// Il fuoco del danno scalda le superfici (e un mezzo bruciato resta caldo a lungo).
		In.FirePowerPerArea = CurrentDamageLook(Record, Now).bFire ? GeoWorld::Models::ThermalFireFlux : 0.0;

		FThermalTrack& Track = ThermalTracks.FindOrAdd(Record.Key);
		if (Visual) { Track.ExtentM = Visual->ExtentM; }
		else if (Track.ExtentM <= 0.0)
		{
			const FModelMatch Match = Models.Find(Record.Kind, Record.ModelId);
			Track.ExtentM = Match.Rule ? Match.Rule->Model.Extent() : 0.0;
		}
		const TSharedPtr<const GeoWorld::Models::FThermalModel, ESPMode::ThreadSafe> Model = ThermalModelFor(Record, Visual, Track.ExtentM);
		if (!Track.Model.IsValid())
		{
			// Appena vista: a regime con le condizioni di adesso (non sappiamo da quanto il motore va).
			GeoWorld::Models::SoakThermal(*Model, Env, In, Track.State);
		}
		else if (Track.Model != Model)
		{
			// Un altro modello (e' arrivato il descrittore, o la grandezza vera): le zone con lo stesso nome tengono la temperatura.
			GeoWorld::Models::FThermalState Remapped;
			GeoWorld::Models::RemapThermal(*Track.Model, Track.State, *Model, Env, In, Remapped);
			Track.State = MoveTemp(Remapped);
		}
		else
		{
			const double Dt = FMath::Clamp((Now - Track.LastTime) * ThermalSpeed, 0.0, 3600.0);
			if (Dt > 0.0) { GeoWorld::Models::StepThermal(*Model, Env, In, Dt, Track.State); }
		}
		Track.Model = Model;
		Track.Environment = Env;
		Track.Inputs = In;
		Track.LastTime = Now;
	});

	if (!bThermalView) { return; }
	for (TPair<FEntityKey, FVisual>& Pair : Visuals)
	{
		if (const FThermalTrack* Track = ThermalTracks.Find(Pair.Key)) { ApplyThermalView(Pair.Value, *Track); }
	}
}

void UGeoEntitySubsystem::ApplyThermalView(FVisual& Visual, const FThermalTrack& Track)
{
	AActor* Actor = Visual.Actor.Get();
	if (!Actor || !Track.Model.IsValid()) { return; }
	const GeoWorld::Models::FThermalModel& Model = *Track.Model;
	const int32 ZoneCount = static_cast<int32>(Model.Zones.size());
	if (ZoneCount == 0) { return; }
	if (!ThermalMaterial.IsValid())
	{
		UMaterialInterface* Emissive = LoadObject<UMaterialInterface>(nullptr, EntityThermalMaterialPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
		bThermalEmissive = Emissive != nullptr;
		ThermalMaterial.Reset(Emissive ? Emissive : LoadObject<UMaterialInterface>(nullptr, EntityMaterialPath, nullptr, LOAD_NoWarn | LOAD_Quiet));
		if (!ThermalMaterial.IsValid()) { return; }
	}
	// Un materiale per zona, e la zona di ogni parte: di nuovo se il modello termico e' cambiato.
	if (Visual.PartZonesModel != Track.Model.Get() || Visual.ThermalMaterials.Num() != ZoneCount)
	{
		Visual.ThermalMaterials.Reset();
		for (int32 Zone = 0; Zone < ZoneCount; ++Zone) { Visual.ThermalMaterials.Add(UMaterialInstanceDynamic::Create(ThermalMaterial.Get(), Actor)); }
		Visual.PartZones.Reset();
		if (Visual.FileModel.IsValid() && Visual.FileModel->Rig.IsValid())
		{
			for (const int32_t Zone : GeoWorld::Models::PartZones(*Visual.FileModel->Rig, Model)) { Visual.PartZones.Add(Zone); }
		}
		Visual.PartZonesModel = Track.Model.Get();
		Visual.bThermalShown = false;
	}
	// I colori di adesso. La luce propria va scalata con la luce della scena: di giorno 1 sarebbe nero.
	double Brightness = 1.0;
	const UWorld* World = GetWorld();
	if (const UGeoSkySubsystem* Sky = World ? World->GetSubsystem<UGeoSkySubsystem>() : nullptr)
	{
		Brightness = FMath::Max(1.0, Sky->GetSceneLux() / GeoWorld::Models::ThermalConstants::Pi);
	}
	const double ZeroC = GeoWorld::Models::ThermalConstants::ZeroCelsiusK;
	for (int32 Zone = 0; Zone < ZoneCount; ++Zone)
	{
		UMaterialInstanceDynamic* Material = Visual.ThermalMaterials[Zone].Get();
		if (!Material || static_cast<size_t>(Zone) >= Track.State.TemperatureK.size()) { continue; }
		double Rgb[3];
		GeoWorld::Models::ThermalColour(Track.State.TemperatureK[static_cast<size_t>(Zone)], ThermalViewMinC + ZeroC, ThermalViewMaxC + ZeroC, Rgb);
		// La tavolozza e' sRGB: FLinearColor(FColor) la porta in lineare.
		const FLinearColor Colour(FColor(static_cast<uint8>(Rgb[0] * 255.0 + 0.5), static_cast<uint8>(Rgb[1] * 255.0 + 0.5), static_cast<uint8>(Rgb[2] * 255.0 + 0.5)));
		if (bThermalEmissive)
		{
			Material->SetVectorParameterValue(TEXT("Tint"), FLinearColor::Black);
			Material->SetVectorParameterValue(TEXT("Emissive"), Colour * static_cast<float>(Brightness));
		}
		else
		{
			Material->SetVectorParameterValue(TEXT("Color"), Colour);
		}
	}
	if (Visual.bThermalShown) { return; }
	// Le parti prendono il materiale della loro zona; le scatole e gli asset quello della prima.
	if (Visual.Parts.Num() > 0)
	{
		for (int32 Index = 0; Index < Visual.Parts.Num(); ++Index)
		{
			UStaticMeshComponent* Mesh = Cast<UStaticMeshComponent>(Visual.Parts[Index].Get());
			if (!Mesh) { continue; }
			const int32 Zone = Visual.PartZones.IsValidIndex(Index) ? FMath::Clamp(Visual.PartZones[Index], 0, ZoneCount - 1) : 0;
			for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot) { Mesh->SetMaterial(Slot, Visual.ThermalMaterials[Zone].Get()); }
		}
	}
	else
	{
		TArray<UStaticMeshComponent*> Meshes;
		Actor->GetComponents<UStaticMeshComponent>(Meshes);
		for (UStaticMeshComponent* Mesh : Meshes)
		{
			for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot) { Mesh->SetMaterial(Slot, Visual.ThermalMaterials[0].Get()); }
		}
	}
	Visual.bThermalShown = true;
}

void UGeoEntitySubsystem::RestoreThermalView(FVisual& Visual, const FEntityRecord* Record)
{
	if (!Visual.bThermalShown) { return; }
	Visual.bThermalShown = false;
	Visual.ThermalMaterials.Reset();
	Visual.PartZonesModel = nullptr;
	// I materiali tornano quelli di serie: l'annerito del danno si rimette al prossimo frame.
	Visual.CharMaterials.Reset();
	Visual.AppliedChar = 0.0;
	AActor* Actor = Visual.Actor.Get();
	if (!Actor) { return; }
	// Le mesh dei modelli hanno i loro materiali: basta togliere quello messo sopra. Le scatole riprendono il colore della fazione.
	if (Visual.Parts.Num() > 0)
	{
		for (const TWeakObjectPtr<USceneComponent>& Part : Visual.Parts)
		{
			UStaticMeshComponent* Mesh = Cast<UStaticMeshComponent>(Part.Get());
			if (!Mesh) { continue; }
			for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot) { Mesh->SetMaterial(Slot, nullptr); }
		}
		return;
	}
	UMaterialInterface* Box = Record ? MaterialFor(Record->Force, Visual.bFallback) : nullptr;
	TArray<UStaticMeshComponent*> Meshes;
	Actor->GetComponents<UStaticMeshComponent>(Meshes);
	for (UStaticMeshComponent* Mesh : Meshes)
	{
		if (CubeMesh.IsValid() && Mesh->GetStaticMesh() == CubeMesh.Get())
		{
			if (Box) { Mesh->SetMaterial(0, Box); }
			continue;
		}
		for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot) { Mesh->SetMaterial(Slot, nullptr); }
	}
}

void UGeoEntitySubsystem::SetThermalView(bool bInEnabled, double MinC, double MaxC)
{
	ThermalViewMinC = MinC;
	ThermalViewMaxC = MaxC > MinC ? MaxC : MinC + 1.0;
	bThermalView = bInEnabled;
	if (bThermalView)
	{
		// I colori al prossimo frame, non fra un secondo.
		NextThermal = 0.0;
		return;
	}
	for (TPair<FEntityKey, FVisual>& Pair : Visuals) { RestoreThermalView(Pair.Value, Registry.Find(Pair.Key)); }
}

bool UGeoEntitySubsystem::DescribeEntityThermal(const FString& Who, TArray<FString>& OutLines) const
{
	using namespace GeoWorld::Models;
	FEntityKey Key;
	FString Label;
	if (!FindRecordKey(Who, Key, Label))
	{
		OutLines.Add(FString::Printf(TEXT("'%s': nessuna entita' con questo nome"), *Who));
		return false;
	}
	const FThermalTrack* Track = ThermalTracks.Find(Key);
	if (!Track || !Track->Model.IsValid())
	{
		OutLines.Add(FString::Printf(TEXT("%s: la termica non l'ha ancora vista (fa un passo al secondo)"), *Label));
		return false;
	}
	const FThermalModel& Model = *Track->Model;
	const FThermalEnvironment& Env = Track->Environment;
	const FThermalInputs& In = Track->Inputs;
	const double ZeroC = ThermalConstants::ZeroCelsiusK;
	OutLines.Add(FString::Printf(TEXT("%s: zone %s; motore %s%s, %.1f m/s rispetto all'aria, %.1f sul suolo"), *Label, *ToFString(Model.Origin),
		In.bEngineOn ? TEXT("acceso") : TEXT("spento"), CommandedEngine.Contains(Key) ? TEXT(" (a mano)") : TEXT(""), In.AirSpeed, In.GroundSpeed));
	const FSolarFlux Sun = SolarFlux(Env.SunAltitudeDeg, Env.CloudCover);
	OutLines.Add(FString::Printf(TEXT("  aria %.1f C, cielo %.1f C, suolo %.1f C, acqua %.1f C; sole a %.0f gradi (%.0f W/m2 diretti), nuvole %d/8"),
		Env.AirK - ZeroC, SkyTemperatureK(Env.AirK, Env.CloudCover) - ZeroC, GroundTemperatureK(Env.AirK, Sun, Env.CloudCover) - ZeroC,
		Env.WaterK - ZeroC, Env.SunAltitudeDeg, Sun.DirectNormal, FMath::RoundToInt(Env.CloudCover * 8.0)));
	// Le parti di ogni zona, se c'e' un attore con un modello da file.
	const FVisual* Visual = Visuals.Find(Key);
	std::vector<int32_t> Zones;
	if (Visual && Visual->FileModel.IsValid() && Visual->FileModel->Rig.IsValid()) { Zones = PartZones(*Visual->FileModel->Rig, Model); }
	for (size_t Index = 0; Index < Model.Zones.size(); ++Index)
	{
		const FThermalZone& Zone = Model.Zones[Index];
		const double T = Index < Track->State.TemperatureK.size() ? Track->State.TemperatureK[Index] : Env.AirK;
		const uint8 Constraint = Index < Track->State.Constraint.size() ? Track->State.Constraint[Index] : 0;
		FString Parts;
		int32 Listed = 0;
		for (size_t Part = 0; Part < Zones.size(); ++Part)
		{
			if (Zones[Part] != static_cast<int32_t>(Index)) { continue; }
			if (++Listed > 6) { Parts += TEXT(", ..."); break; }
			Parts += (Parts.IsEmpty() ? TEXT("") : TEXT(", ")) + ToFString(Visual->FileModel->Rig->Parts[Part].Name);
		}
		OutLines.Add(FString::Printf(TEXT("  %-12s %7.1f C, emissivita' %.2f%s%s"), *ToFString(Zone.Name), T - ZeroC, Zone.Emissivity,
			Constraint == 1 ? TEXT(" (fissa)") : Constraint == 2 ? TEXT(" (al termostato)") : TEXT(""),
			Parts.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" - parti: %s"), *Parts)));
	}
	for (const std::string& Warning : Model.Warnings) { OutLines.Add(TEXT("  avviso: ") + ToFString(Warning)); }
	return true;
}

TArray<FString> UGeoEntitySubsystem::DescribeThermalEnvironment() const
{
	TArray<FString> Lines;
	Lines.Add(FString::Printf(TEXT("Termica: %d entita', un passo al secondo, tempo x%.0f; falsi colori %s (da %.0f a %.0f C)"), ThermalTracks.Num(),
		ThermalSpeed, bThermalView ? TEXT("accesi") : TEXT("spenti"), ThermalViewMinC, ThermalViewMaxC));
	for (const TPair<FEntityKey, FThermalTrack>& Pair : ThermalTracks)
	{
		// Il sole e le nuvole sono gli stessi per tutte: basta la prima.
		const GeoWorld::Models::FThermalEnvironment& Env = Pair.Value.Environment;
		const GeoWorld::Models::FSolarFlux Sun = GeoWorld::Models::SolarFlux(Env.SunAltitudeDeg, Env.CloudCover);
		Lines.Add(FString::Printf(TEXT("  sole a %.0f gradi (%.0f W/m2 diretti, %.0f diffusi), nuvole %d/8, acqua %.1f C"), Env.SunAltitudeDeg,
			Sun.DirectNormal, Sun.DiffuseHorizontal, FMath::RoundToInt(Env.CloudCover * 8.0), Env.WaterK - GeoWorld::Models::ThermalConstants::ZeroCelsiusK));
		break;
	}
	if (bThermalView && ThermalMaterial.IsValid() && !bThermalEmissive)
	{
		Lines.Add(TEXT("  i falsi colori usano BasicShapeMaterial (illuminato): manca M_GeoEntity, geo.Imagery.CreateMaterial per la luce propria"));
	}
	return Lines;
}

bool UGeoEntitySubsystem::SoakEntityThermal(const FString& Who, FString& OutMessage)
{
	const FString Wanted = Who.TrimStartAndEnd();
	if (Wanted.IsEmpty() || Wanted.Equals(TEXT("all"), ESearchCase::IgnoreCase) || Wanted.Equals(TEXT("tutte"), ESearchCase::IgnoreCase))
	{
		int32 Count = 0;
		for (TPair<FEntityKey, FThermalTrack>& Pair : ThermalTracks)
		{
			if (!Pair.Value.Model.IsValid()) { continue; }
			GeoWorld::Models::SoakThermal(*Pair.Value.Model, Pair.Value.Environment, Pair.Value.Inputs, Pair.Value.State);
			++Count;
		}
		OutMessage = FString::Printf(TEXT("%d entita' allo stato stazionario di adesso"), Count);
		NextThermal = 0.0;
		return true;
	}
	FEntityKey Key;
	FString Label;
	FThermalTrack* Track = FindRecordKey(Wanted, Key, Label) ? ThermalTracks.Find(Key) : nullptr;
	if (!Track || !Track->Model.IsValid())
	{
		OutMessage = FString::Printf(TEXT("'%s': nessuna entita' con la termica con questo nome"), *Who);
		return false;
	}
	GeoWorld::Models::SoakThermal(*Track->Model, Track->Environment, Track->Inputs, Track->State);
	OutMessage = FString::Printf(TEXT("%s: allo stato stazionario (motore %s)"), *Label, Track->Inputs.bEngineOn ? TEXT("acceso") : TEXT("spento"));
	NextThermal = 0.0;
	return true;
}

bool UGeoEntitySubsystem::SetEntityEngine(const FString& Who, int32 State, FString& OutMessage)
{
	FEntityKey Key;
	FString Label;
	if (!FindRecordKey(Who, Key, Label))
	{
		OutMessage = FString::Printf(TEXT("'%s': nessuna entita' con questo nome"), *Who);
		return false;
	}
	if (State < 0)
	{
		CommandedEngine.Remove(Key);
		OutMessage = FString::Printf(TEXT("%s: il motore torna come lo dice il protocollo"), *Label);
	}
	else
	{
		CommandedEngine.Add(Key, State != 0);
		OutMessage = FString::Printf(TEXT("%s: motore %s (a mano: la termica, i rotori)"), *Label, State != 0 ? TEXT("acceso") : TEXT("spento"));
	}
	NextThermal = 0.0;
	return true;
}

bool UGeoEntitySubsystem::GetEntityThermal(const FEntityKey& Key, TArray<FString>& OutZones, TArray<double>& OutTemperatureK, TArray<double>& OutEmissivity) const
{
	const FThermalTrack* Track = ThermalTracks.Find(Key);
	if (!Track || !Track->Model.IsValid()) { return false; }
	OutZones.Reset();
	OutTemperatureK.Reset();
	OutEmissivity.Reset();
	for (size_t Index = 0; Index < Track->Model->Zones.size() && Index < Track->State.TemperatureK.size(); ++Index)
	{
		OutZones.Add(ToFString(Track->Model->Zones[Index].Name));
		OutTemperatureK.Add(Track->State.TemperatureK[Index]);
		OutEmissivity.Add(Track->Model->Zones[Index].Emissivity);
	}
	return true;
}

// ============================================================================
//  Collisioni e interrogazioni (docs/modelli-design.md, sezione 16)
// ============================================================================

bool UGeoEntitySubsystem::RootToEcef(const FEntityRecord& Record, const FVisual& Visual, double Now, GeoWorld::Models::FAffine& OutRootToWorld) const
{
	const FDrawnPose Pose = Registry.PoseAt(Record, Now);
	Core::FEcef Position = Pose.Position;
	// Chi sta appoggiato sta sul terreno disegnato, come lo disegna ComputeTransform.
	if (Record.bClampToGround && Visual.bHasGround)
	{
		Core::FGeodetic Where = Core::EcefToGeodetic(Position);
		Where.HeightM = Visual.GroundM;
		Position = Core::GeodeticToEcef(Where);
	}
	// Gli assi dell'attore nell'ECEF: avanti e destra sono quelli del corpo, l'alto e' il suo -Z (il corpo ha Z in giu').
	const Core::FEcef Forward = Pose.Orientation.Rotate(Core::FEcef{ 1.0, 0.0, 0.0 });
	const Core::FEcef Right = Pose.Orientation.Rotate(Core::FEcef{ 0.0, 1.0, 0.0 });
	const Core::FEcef Up = Pose.Orientation.Rotate(Core::FEcef{ 0.0, 0.0, -1.0 });
	const double X[3] = { Forward.X, Forward.Y, Forward.Z }, Y[3] = { Right.X, Right.Y, Right.Z }, Z[3] = { Up.X, Up.Y, Up.Z };
	const double Origin[3] = { Position.X, Position.Y, Position.Z };
	OutRootToWorld = GeoWorld::Models::FAffine::FromColumns(X, Y, Z, Origin);
	return true;
}

double UGeoEntitySubsystem::MassOf(const FEntityRecord& Record, const FVisual* Visual) const
{
	if (Visual && Visual->Collision.IsValid() && Visual->Collision->MassKg > 0.0) { return Visual->Collision->MassKg; }
	return GeoWorld::Models::DefaultMassKg(Record.Kind.Kind, Record.Kind.Domain, Visual ? Visual->ExtentM : 0.0);
}

void UGeoEntitySubsystem::UpdateCollisions(double Now)
{
	// 1. Le forme di questo frame, nel mondo: servono anche alle interrogazioni.
	WorldShapes.Reset();
	for (TPair<FEntityKey, FVisual>& Pair : Visuals)
	{
		const FVisual& Visual = Pair.Value;
		const FEntityRecord* Record = Registry.Find(Pair.Key);
		if (!Record || !Visual.Collision.IsValid() || !Visual.Actor.IsValid()) { continue; }
		GeoWorld::Models::FAffine RootToWorld;
		if (!RootToEcef(*Record, Visual, Now, RootToWorld)) { continue; }
		const bool bRig = Visual.FileModel.IsValid() && Visual.FileModel->Rig.IsValid() && Visual.Parts.Num() > 0;
		FEntityShapes& Entry = WorldShapes.Add(Pair.Key);
		Entry.Shapes = GeoWorld::Models::PlaceShapes(*Visual.Collision, bRig ? Visual.FileModel->Rig.Get() : nullptr, bRig ? &Visual.RigState : nullptr, RootToWorld);
		GeoWorld::Models::BoundingSphere(Entry.Shapes, Entry.Center, Entry.Radius);
	}
	if (bShowShapes) { DrawShapes(); }
	if (!bCollisions)
	{
		ContactTracker.Clear();
		return;
	}

	// 2. Chi tocca chi: la griglia sulle sfere, poi le forme vere.
	struct FTouch
	{
		FEntityKey A, B;
		bool bTerrain = false;
		GeoWorld::Models::FContact Contact;
		int32 PartA = -1, PartB = -1;
		std::pair<uint64_t, uint64_t> Id;
	};
	std::vector<FTouch> Touches;
	TArray<FEntityKey> Keys;
	std::vector<std::array<double, 4>> Spheres;
	for (const TPair<FEntityKey, FEntityShapes>& Pair : WorldShapes)
	{
		Keys.Add(Pair.Key);
		Spheres.push_back({ Pair.Value.Center[0], Pair.Value.Center[1], Pair.Value.Center[2], Pair.Value.Radius });
	}
	for (const std::pair<int32_t, int32_t>& Candidate : GeoWorld::Models::FindPairs(Spheres, 50.0))
	{
		FTouch Touch;
		Touch.A = Keys[Candidate.first];
		Touch.B = Keys[Candidate.second];
		int32_t PartA = -1, PartB = -1;
		if (!GeoWorld::Models::OverlapEntities(WorldShapes[Touch.A].Shapes, WorldShapes[Touch.B].Shapes, Touch.Contact, PartA, PartB)) { continue; }
		Touch.PartA = PartA;
		Touch.PartB = PartB;
		Touch.Id = { EntityContactId(Touch.A), EntityContactId(Touch.B) };
		Touches.push_back(Touch);
	}
	// Il terreno: per gli aerei e le munizioni non appoggiati (un'auto sul terreno lo tocca sempre: non e' un urto).
	const UWorld* World = GetWorld();
	const Entities::FGroundSampler Ground = [World](double LatDeg, double LonDeg, double& OutHeight) { return UGeoPositionHudSubsystem::GroundHeightAt(World, LonDeg, LatDeg, OutHeight); };
	for (const TPair<FEntityKey, FEntityShapes>& Pair : WorldShapes)
	{
		const FEntityRecord* Record = Registry.Find(Pair.Key);
		if (!Record || Record->bClampToGround || !(Record->Kind.Kind == 2 || (Record->Kind.Kind == 1 && Record->Kind.Domain == 2))) { continue; }
		const Core::FEcef Center{ Pair.Value.Center[0], Pair.Value.Center[1], Pair.Value.Center[2] };
		double Above = 0.0;
		if (!Entities::HeightAboveTerrain(Center, Ground, Above) || Above > Pair.Value.Radius + 1.0) { continue; }
		// Il punto piu' basso sotto il suolo, fra gli spigoli delle scatole e gli estremi delle capsule.
		double Deepest = 0.0;
		Core::FEcef DeepestPoint;
		int32 DeepestPart = -1;
		for (const GeoWorld::Models::FWorldShape& Shape : Pair.Value.Shapes)
		{
			TArray<Core::FEcef, TInlineAllocator<8>> Points;
			if (Shape.Type == GeoWorld::Models::EShapeType::Box)
			{
				for (int32 Corner = 0; Corner < 8; ++Corner)
				{
					Core::FEcef P{ Shape.Center[0], Shape.Center[1], Shape.Center[2] };
					for (int32 Axis = 0; Axis < 3; ++Axis)
					{
						const double Sign = (Corner >> Axis) & 1 ? 1.0 : -1.0;
						P = P + Core::FEcef{ Shape.Axis[Axis][0], Shape.Axis[Axis][1], Shape.Axis[Axis][2] } * (Sign * Shape.Half[Axis]);
					}
					Points.Add(P);
				}
			}
			else
			{
				for (const double Sign : { -1.0, 1.0 })
				{
					Points.Add(Core::FEcef{ Shape.Center[0], Shape.Center[1], Shape.Center[2] }
						+ Core::FEcef{ Shape.Axis[0][0], Shape.Axis[0][1], Shape.Axis[0][2] } * (Sign * Shape.Half[0]));
				}
			}
			for (const Core::FEcef& P : Points)
			{
				double H = 0.0;
				if (!Entities::HeightAboveTerrain(P, Ground, H)) { continue; }
				if (Shape.Type == GeoWorld::Models::EShapeType::Capsule) { H -= Shape.Radius; }
				if (H < Deepest) { Deepest = H; DeepestPoint = P; DeepestPart = Shape.Part; }
			}
		}
		if (Deepest >= 0.0) { continue; }
		FTouch Touch;
		Touch.A = Pair.Key;
		Touch.bTerrain = true;
		const Core::FGeodetic Where = Core::EcefToGeodetic(DeepestPoint);
		const Core::FEcef Normal = Entities::TerrainNormal(Where.LatRad, Where.LonRad, Ground, 2.0);
		for (int32 I = 0; I < 3; ++I) { Touch.Contact.Point[I] = I == 0 ? DeepestPoint.X : (I == 1 ? DeepestPoint.Y : DeepestPoint.Z); }
		// La normale da A (l'entita') verso B (il terreno): in giu'.
		Touch.Contact.Normal[0] = -Normal.X;
		Touch.Contact.Normal[1] = -Normal.Y;
		Touch.Contact.Normal[2] = -Normal.Z;
		Touch.Contact.Depth = -Deepest;
		Touch.PartA = DeepestPart;
		Touch.Id = { EntityContactId(Pair.Key), EntityTerrainContactId };
		Touches.push_back(Touch);
	}

	// 3. Gli eventi: solo i contatti nuovi.
	std::vector<std::pair<uint64_t, uint64_t>> Ids;
	for (const FTouch& Touch : Touches) { Ids.push_back(Touch.Id); }
	const std::vector<std::pair<uint64_t, uint64_t>> Started = ContactTracker.Update(Ids);
	if (Started.empty()) { return; }
	const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	for (const FTouch& Touch : Touches)
	{
		std::pair<uint64_t, uint64_t> Sorted = Touch.Id;
		if (Sorted.first > Sorted.second) { std::swap(Sorted.first, Sorted.second); }
		if (std::find(Started.begin(), Started.end(), Sorted) == Started.end()) { continue; }
		const FEntityRecord* RecordA = Registry.Find(Touch.A);
		const FEntityRecord* RecordB = Touch.bTerrain ? nullptr : Registry.Find(Touch.B);
		if (!RecordA || (!Touch.bTerrain && !RecordB)) { continue; }
		// La velocita' relativa lungo la normale, e l'energia che si perde (il terreno ha massa infinita).
		const Core::FEcef VelocityA = Registry.PoseAt(*RecordA, Now).Velocity;
		const Core::FEcef VelocityB = RecordB ? Registry.PoseAt(*RecordB, Now).Velocity : Core::FEcef{};
		const Core::FEcef Relative = VelocityA - VelocityB;
		const double NormalSpeed = FMath::Abs(Relative.X * Touch.Contact.Normal[0] + Relative.Y * Touch.Contact.Normal[1] + Relative.Z * Touch.Contact.Normal[2]);
		const double MassA = MassOf(*RecordA, Visuals.Find(Touch.A));
		const double MassB = RecordB ? MassOf(*RecordB, Visuals.Find(Touch.B)) : 0.0;
		const double Energy = GeoWorld::Models::ImpactEnergyJ(MassA, MassB, NormalSpeed);
		const FString LabelA = EntityRecordLabel(*RecordA);
		const FString LabelB = RecordB ? EntityRecordLabel(*RecordB) : FString(TEXT("terreno"));
		const Core::FEcef Point{ Touch.Contact.Point[0], Touch.Contact.Point[1], Touch.Contact.Point[2] };
		const Core::FGeodetic Where = Core::EcefToGeodetic(Point);
		const FString Text = FString::Printf(TEXT("%s contro %s: %.1f m/s, %.0f kJ, a %.5f %.5f quota %.0f m"), *LabelA, *LabelB, NormalSpeed,
			Energy / 1000.0, Where.LatRad / Core::DegToRad, Where.LonRad / Core::DegToRad, Where.HeightM);
		RecentCollisions.Insert(Text, 0);
		if (RecentCollisions.Num() > 50) { RecentCollisions.SetNum(50); }
		++CollisionCount;
		UE_LOG(LogGeoWorld, Log, TEXT("[GeoEntities] collisione: %s"), *Text);
		FVector Location = FVector::ZeroVector;
		if (Georeference)
		{
			const Core::FUnrealPos Unreal = Georeference->GetSnapshot().Georeference.EcefToUnreal(Point);
			Location = FVector(Unreal.X, Unreal.Y, Unreal.Z);
		}
		OnEntityCollision.Broadcast(LabelA, LabelB, Location, static_cast<float>(NormalSpeed), static_cast<float>(Energy));
		// Il danno: l'energia sulle parti che si sono toccate (il terreno non si rompe).
		ApplyDamage(Touch.A, Touch.PartA, Energy, Now);
		if (!Touch.bTerrain) { ApplyDamage(Touch.B, Touch.PartB, Energy, Now); }
	}
}

void UGeoEntitySubsystem::DrawShapes() const
{
	UWorld* World = GetWorld();
	const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	if (!Georeference) { return; }
	const FGeoreferenceSnapshot Snapshot = Georeference->GetSnapshot();
	const auto ToUnreal = [&Snapshot](const Core::FEcef& P)
	{
		const Core::FUnrealPos U = Snapshot.Georeference.EcefToUnreal(P);
		return FVector(U.X, U.Y, U.Z);
	};
	for (const TPair<FEntityKey, FEntityShapes>& Pair : WorldShapes)
	{
		for (const GeoWorld::Models::FWorldShape& Shape : Pair.Value.Shapes)
		{
			const Core::FEcef Center{ Shape.Center[0], Shape.Center[1], Shape.Center[2] };
			const Core::FEcef Axis[3] = { { Shape.Axis[0][0], Shape.Axis[0][1], Shape.Axis[0][2] }, { Shape.Axis[1][0], Shape.Axis[1][1], Shape.Axis[1][2] },
				{ Shape.Axis[2][0], Shape.Axis[2][1], Shape.Axis[2][2] } };
			if (Shape.Type == GeoWorld::Models::EShapeType::Box)
			{
				// I 12 spigoli: fra gli 8 vertici che differiscono in un solo segno.
				FVector Corners[8];
				for (int32 Corner = 0; Corner < 8; ++Corner)
				{
					Core::FEcef P = Center;
					for (int32 A = 0; A < 3; ++A) { P = P + Axis[A] * (((Corner >> A) & 1 ? 1.0 : -1.0) * Shape.Half[A]); }
					Corners[Corner] = ToUnreal(P);
				}
				for (int32 Corner = 0; Corner < 8; ++Corner)
				{
					for (int32 A = 0; A < 3; ++A)
					{
						const int32 Other = Corner ^ (1 << A);
						if (Other > Corner) { DrawDebugLine(World, Corners[Corner], Corners[Other], FColor::Orange, false, -1.0f, 0, 2.0f); }
					}
				}
			}
			else
			{
				const FVector P = ToUnreal(Center - Axis[0] * Shape.Half[0]), Q = ToUnreal(Center + Axis[0] * Shape.Half[0]);
				const float Radius = static_cast<float>(Shape.Radius * Units::MetersToUu);
				DrawDebugSphere(World, P, Radius, 12, FColor::Orange, false, -1.0f, 0, 1.5f);
				if (Shape.Half[0] > 0.0)
				{
					DrawDebugSphere(World, Q, Radius, 12, FColor::Orange, false, -1.0f, 0, 1.5f);
					DrawDebugLine(World, P, Q, FColor::Orange, false, -1.0f, 0, 2.0f);
				}
			}
		}
	}
}

bool UGeoEntitySubsystem::HeightOfTerrain(double LatDeg, double LonDeg, double& OutHeightM) const
{
	return UGeoPositionHudSubsystem::GroundHeightAt(GetWorld(), LonDeg, LatDeg, OutHeightM);
}

bool UGeoEntitySubsystem::HeightAboveTerrain(const FEntityKey& Key, double& OutM) const
{
	const FEntityRecord* Record = Registry.Find(Key);
	if (!Record) { return false; }
	const UWorld* World = GetWorld();
	const Entities::FGroundSampler Ground = [World](double LatDeg, double LonDeg, double& OutHeight) { return UGeoPositionHudSubsystem::GroundHeightAt(World, LonDeg, LatDeg, OutHeight); };
	return Entities::HeightAboveTerrain(Registry.PoseAt(*Record, FPlatformTime::Seconds()).Position, Ground, OutM);
}

bool UGeoEntitySubsystem::TraceSegment(const Core::FEcef& From, const Core::FEcef& To, bool bTerrain, bool bEntities, const TArray<FEntityKey>& Ignore,
	FQueryHit& OutHit) const
{
	bool bHit = false;
	double BestT = 2.0;
	const double Length = (To - From).Length();
	if (bTerrain)
	{
		const UWorld* World = GetWorld();
		const Entities::FGroundSampler Ground = [World](double LatDeg, double LonDeg, double& OutHeight) { return UGeoPositionHudSubsystem::GroundHeightAt(World, LonDeg, LatDeg, OutHeight); };
		// Un passo piu' corto delle maglie del terreno vicino (e mai piu' di 2000 campioni).
		Entities::FTerrainHit Terrain;
		if (Entities::SegmentTerrain(From, To, Ground, FMath::Clamp(Length / 2000.0, 2.0, 30.0), Terrain))
		{
			bHit = true;
			BestT = Terrain.T;
			OutHit = FQueryHit{};
			OutHit.bTerrain = true;
			OutHit.Label = TEXT("terreno");
			OutHit.Point = Terrain.Point;
			OutHit.Normal = Terrain.Normal;
			OutHit.DistanceM = Terrain.DistanceM;
		}
	}
	if (bEntities)
	{
		const double P0[3] = { From.X, From.Y, From.Z }, P1[3] = { To.X, To.Y, To.Z };
		const Core::FEcef Direction = To - From;
		for (const TPair<FEntityKey, FEntityShapes>& Pair : WorldShapes)
		{
			if (Ignore.Contains(Pair.Key)) { continue; }
			// Prima la sfera: il punto del segmento piu' vicino al centro.
			const Core::FEcef Center{ Pair.Value.Center[0], Pair.Value.Center[1], Pair.Value.Center[2] };
			const double Along = Length > 0.0 ? FMath::Clamp((Center - From).Dot(Direction) / (Length * Length), 0.0, 1.0) : 0.0;
			if ((From + Direction * Along - Center).Length() > Pair.Value.Radius) { continue; }
			double T = 0.0, Normal[3];
			int32_t Part = -1;
			if (!GeoWorld::Models::SegmentEntity(Pair.Value.Shapes, P0, P1, T, Normal, Part) || T >= BestT) { continue; }
			bHit = true;
			BestT = T;
			OutHit = FQueryHit{};
			OutHit.Entity = Pair.Key;
			const FEntityRecord* Record = Registry.Find(Pair.Key);
			OutHit.Label = Record ? EntityRecordLabel(*Record) : FString(TEXT("?"));
			const FVisual* Visual = Visuals.Find(Pair.Key);
			if (Visual && Visual->FileModel.IsValid() && Visual->FileModel->Rig.IsValid() && Part >= 0 && static_cast<size_t>(Part) < Visual->FileModel->Rig->Parts.size())
			{
				OutHit.PartName = ToFString(Visual->FileModel->Rig->Parts[static_cast<size_t>(Part)].Name);
			}
			OutHit.Point = From + Direction * T;
			OutHit.Normal = Core::FEcef{ Normal[0], Normal[1], Normal[2] };
			OutHit.DistanceM = Length * T;
		}
	}
	return bHit;
}

bool UGeoEntitySubsystem::ResolvePoint(const FString& What, Core::FEcef& OutPoint, TArray<FEntityKey>& OutKeys, FString& OutLabel) const
{
	if (What.Equals(TEXT("camera"), ESearchCase::IgnoreCase))
	{
		UWorld* World = GetWorld();
		const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
		FVector Camera = FVector::ZeroVector;
		if (!Georeference || !Georeference->GetActiveViewLocation(Camera)) { return false; }
		OutPoint = Georeference->GetSnapshot().UnrealToEcef(Camera);
		OutLabel = TEXT("la camera");
		return true;
	}
	FEntityKey Key;
	if (!FindRecordKey(What, Key, OutLabel)) { return false; }
	OutKeys.Add(Key);
	// Il centro delle sue forme se e' a schermo, se no la radice.
	if (const FEntityShapes* Shapes = WorldShapes.Find(Key))
	{
		OutPoint = Core::FEcef{ Shapes->Center[0], Shapes->Center[1], Shapes->Center[2] };
		return true;
	}
	const FEntityRecord* Record = Registry.Find(Key);
	if (!Record) { return false; }
	OutPoint = Registry.PoseAt(*Record, FPlatformTime::Seconds()).Position;
	return true;
}

TArray<FString> UGeoEntitySubsystem::DescribeCollisions(int32 MaxLines) const
{
	TArray<FString> Lines;
	Lines.Add(FString::Printf(TEXT("Collisioni %s: %lld in tutto, %d contatti adesso, %d entita' con le forme"), bCollisions ? TEXT("accese") : TEXT("spente"),
		CollisionCount, static_cast<int32>(ContactTracker.Count()), WorldShapes.Num()));
	for (int32 Index = 0; Index < RecentCollisions.Num() && Index < MaxLines; ++Index) { Lines.Add(TEXT("  ") + RecentCollisions[Index]); }
	return Lines;
}

bool UGeoEntitySubsystem::DescribeEntityShapes(const FString& Who, TArray<FString>& OutLines) const
{
	FString Label;
	const FVisual* Visual = FindVisual(Who, Label);
	if (!Visual || !Visual->Collision.IsValid())
	{
		OutLines.Add(FString::Printf(TEXT("'%s': nessuna entita' a schermo con questo nome"), *Who));
		return false;
	}
	const GeoWorld::Models::FCollisionModel& Model = *Visual->Collision;
	const FEntityRecord* Record = nullptr;
	for (const TPair<FEntityKey, FVisual>& Pair : Visuals) { if (&Pair.Value == Visual) { Record = Registry.Find(Pair.Key); break; } }
	OutLines.Add(FString::Printf(TEXT("%s: %d forme (%s), massa %.0f kg%s"), *Label, static_cast<int32>(Model.Shapes.size()),
		Model.bFromDescriptor ? TEXT("dal descrittore") : TEXT("le scatole delle parti"), Record ? MassOf(*Record, Visual) : Model.MassKg,
		Model.MassKg > 0.0 ? TEXT(" (dal descrittore)") : TEXT(" (di serie)")));
	const GeoWorld::Models::FModelRig* Rig = Visual->FileModel.IsValid() && Visual->FileModel->Rig.IsValid() ? Visual->FileModel->Rig.Get() : nullptr;
	for (const GeoWorld::Models::FCollisionShape& Shape : Model.Shapes)
	{
		const FString Part = Rig && Shape.Part >= 0 && static_cast<size_t>(Shape.Part) < Rig->Parts.size() ? ToFString(Rig->Parts[static_cast<size_t>(Shape.Part)].Name) : FString(TEXT("radice"));
		if (Shape.Type == GeoWorld::Models::EShapeType::Box)
		{
			OutLines.Add(FString::Printf(TEXT("  scatola '%s' sulla parte '%s': %.2f x %.2f x %.2f m"), *ToFString(Shape.Name), *Part,
				2.0 * Shape.Half[0], 2.0 * Shape.Half[1], 2.0 * Shape.Half[2]));
		}
		else
		{
			OutLines.Add(FString::Printf(TEXT("  %s '%s' sulla parte '%s': raggio %.2f m%s"), Shape.Half[0] > 0.0 ? TEXT("capsula") : TEXT("sfera"),
				*ToFString(Shape.Name), *Part, Shape.Radius, Shape.Half[0] > 0.0 ? *FString::Printf(TEXT(", lunga %.2f m"), 2.0 * Shape.Half[0]) : TEXT("")));
		}
	}
	for (const std::string& Warning : Model.Warnings) { OutLines.Add(TEXT("  avviso: ") + ToFString(Warning)); }
	return true;
}

// ============================================================================
//  Il danno (docs/modelli-design.md, sezione 17)
// ============================================================================

namespace
{
	/** L'alto geodetico (versore ECEF) in un punto. */
	Core::FEcef EntityGeodeticUp(const Core::FEcef& Point)
	{
		const Core::FGeodetic G = Core::EcefToGeodetic(Point);
		return Core::FEcef{ std::cos(G.LatRad) * std::cos(G.LonRad), std::cos(G.LatRad) * std::sin(G.LonRad), std::sin(G.LatRad) };
	}
}

GeoWorld::Models::FDamageLook UGeoEntitySubsystem::CurrentDamageLook(const FEntityRecord& Record, double Now) const
{
	static const GeoWorld::Models::FDamageState Intact;
	const GeoWorld::Models::FDamageState* State = DamageStates.Find(Record.Key);
	double BurnMinutes = 10.0;
	if (const FVisual* Visual = Visuals.Find(Record.Key))
	{
		if (Visual->Damage.IsValid()) { BurnMinutes = Visual->Damage->BurnMinutes; }
	}
	return GeoWorld::Models::DamageLook(static_cast<int32>(Record.Appearance.Damage), Record.Appearance.bSmoke, Record.Appearance.bFlames,
		State ? *State : Intact, BurnMinutes, Now);
}

void UGeoEntitySubsystem::ApplyDamage(const FEntityKey& Key, int32 Part, double EnergyJ, double Now)
{
	const FEntityRecord* Record = Registry.Find(Key);
	if (!Record) { return; }
	const FVisual* Visual = Visuals.Find(Key);
	GeoWorld::Models::FDamageState& State = DamageStates.FindOrAdd(Key);
	const bool bRig = Visual && Visual->FileModel.IsValid() && Visual->FileModel->Rig.IsValid();
	GeoWorld::Models::InitDamage(State, bRig ? Visual->FileModel->Rig->Parts.size() : 1);
	// La robustezza: quella del descrittore, o 50 J per chilo (un'auto di 1500 kg: 75 kJ per parte).
	double Toughness = Visual && Visual->Damage.IsValid() ? Visual->Damage->ToughnessJ : 0.0;
	if (Toughness <= 0.0) { Toughness = MassOf(*Record, Visual) * EntityToughnessPerKg; }
	const int32 Before = State.Level;
	GeoWorld::Models::ApplyImpact(State, Part, EnergyJ, Toughness, Now);
	if (State.Level != Before)
	{
		UE_LOG(LogGeoWorld, Log, TEXT("[GeoEntities] %s: danno %s (%.0f kJ)"), *EntityRecordLabel(*Record),
			UTF8_TO_TCHAR(GeoWorld::Models::DamageLevelName(State.Level)), EnergyJ / 1000.0);
	}
}

void UGeoEntitySubsystem::UpdateDamage(double Now, double DeltaSeconds)
{
	for (TPair<FEntityKey, FVisual>& Pair : Visuals)
	{
		FVisual& Visual = Pair.Value;
		const FEntityRecord* Record = Registry.Find(Pair.Key);
		if (!Record || !Visual.Actor.IsValid()) { continue; }
		const GeoWorld::Models::FDamageLook Look = CurrentDamageLook(*Record, Now);
		const bool bRig = Visual.FileModel.IsValid() && Visual.FileModel->Rig.IsValid() && Visual.Parts.Num() > 0;
		if (Look.Level != Visual.AppliedDamageLevel)
		{
			// Lo switch del danno del modello, se c'e'.
			if (bRig && Visual.Damage.IsValid())
			{
				const int32 Mask = GeoWorld::Models::DamageSwitchMask(*Visual.Damage, Look.Level);
				const int32 Switch = Visual.Damage->Switch;
				if (Mask >= 0 && Switch >= 0 && static_cast<size_t>(Switch) < Visual.RigState.Masks.size())
				{
					Visual.RigState.Masks[static_cast<size_t>(Switch)] = Mask;
					ApplyRig(Visual, bHaveLastCamera ? &LastCamera : nullptr);
				}
			}
			// Distrutta: le parti volano via. Riparata: tornano.
			if (Look.Level >= GeoWorld::Models::DamageDestroyed && !Visual.bDetached)
			{
				SpawnDebris(*Record, Visual, Now);
				Visual.bDetached = true;
			}
			else if (Look.Level < GeoWorld::Models::DamageDestroyed && Visual.bDetached)
			{
				for (const int32 Part : Visual.HiddenParts)
				{
					if (Visual.Parts.IsValidIndex(Part) && Visual.Parts[Part].IsValid()) { Visual.Parts[Part]->SetVisibility(true, true); }
				}
				Visual.HiddenParts.Reset();
				Visual.bDetached = false;
			}
			Visual.AppliedDamageLevel = Look.Level;
		}
		if (!Visual.bThermalShown && FMath::Abs(Look.Char - Visual.AppliedChar) > 0.01) { ApplyCharLook(Visual, Look.Char, *Record); }
		UpdateEffects(Visual, *Record, Look, Now, DeltaSeconds);
		UpdateMotionEffects(Visual, *Record, Now, DeltaSeconds);
	}
	UpdateDebris(DeltaSeconds);
}

void UGeoEntitySubsystem::ApplyCharLook(FVisual& Visual, double Char, const FEntityRecord& Record)
{
	AActor* Actor = Visual.Actor.Get();
	if (!Actor) { return; }
	if (Char <= 0.001)
	{
		ClearCharLook(Visual, &Record);
		Visual.AppliedChar = 0.0;
		return;
	}
	// Una volta i materiali anneriti (copie per questa entita': gli altri con lo stesso modello restano puliti), poi solo il colore.
	if (Visual.CharMaterials.Num() == 0)
	{
		if (Visual.Parts.Num() > 0)
		{
			for (const TWeakObjectPtr<USceneComponent>& Part : Visual.Parts)
			{
				UStaticMeshComponent* Mesh = Cast<UStaticMeshComponent>(Part.Get());
				if (!Mesh) { continue; }
				for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
				{
					UMaterialInterface* Original = Mesh->GetMaterial(Slot);
					if (!Original) { continue; }
					UMaterialInstanceDynamic* Copy = UMaterialInstanceDynamic::Create(Original, Actor);
					Mesh->SetMaterial(Slot, Copy);
					Visual.CharMaterials.Add(FVisual::FCharMaterial{ Mesh, Slot, Copy });
				}
			}
		}
		else
		{
			// Le scatole: il colore della fazione, sempre piu' scuro (Slot -1).
			UMaterialInterface* Box = MaterialFor(Record.Force, Visual.bFallback);
			TArray<UStaticMeshComponent*> Meshes;
			Actor->GetComponents<UStaticMeshComponent>(Meshes);
			UMaterialInstanceDynamic* Copy = Box ? UMaterialInstanceDynamic::Create(Box, Actor) : nullptr;
			for (UStaticMeshComponent* Mesh : Meshes)
			{
				if (!Copy || !CubeMesh.IsValid() || Mesh->GetStaticMesh() != CubeMesh.Get()) { continue; }
				Mesh->SetMaterial(0, Copy);
				Visual.CharMaterials.Add(FVisual::FCharMaterial{ Mesh, -1, Copy });
			}
		}
	}
	const float Keep = static_cast<float>(1.0 - 0.85 * FMath::Clamp(Char, 0.0, 1.0));
	const FLinearColor Tint(Keep, Keep * 0.97f, Keep * 0.94f);
	const int32 ForceSlot = Visual.bFallback ? 4 : FMath::Clamp(static_cast<int32>(Record.Force), 0, 3);
	for (const FVisual::FCharMaterial& Entry : Visual.CharMaterials)
	{
		UMaterialInstanceDynamic* Material = Entry.Material.Get();
		if (!Material) { continue; }
		if (Entry.Slot >= 0) { Material->SetVectorParameterValue(TEXT("Tint"), Tint); }
		else { Material->SetVectorParameterValue(TEXT("Color"), EntityForceColours[ForceSlot] * Tint); }
	}
	Visual.AppliedChar = Char;
}

void UGeoEntitySubsystem::ClearCharLook(FVisual& Visual, const FEntityRecord* Record)
{
	UMaterialInterface* Box = Record ? MaterialFor(Record->Force, Visual.bFallback) : nullptr;
	for (const FVisual::FCharMaterial& Entry : Visual.CharMaterials)
	{
		UStaticMeshComponent* Mesh = Entry.Component.Get();
		if (!Mesh) { continue; }
		if (Entry.Slot >= 0) { Mesh->SetMaterial(Entry.Slot, nullptr); }
		else if (Box) { Mesh->SetMaterial(0, Box); }
	}
	Visual.CharMaterials.Reset();
}

bool UGeoEntitySubsystem::EnsureEffectAssets()
{
	if (!SphereMesh.IsValid())
	{
		SphereMesh.Reset(LoadObject<UStaticMesh>(nullptr, EntitySphereMeshPath, nullptr, LOAD_NoWarn | LOAD_Quiet));
		if (!SphereMesh.IsValid()) { return false; }
	}
	if (!EffectMaterial.IsValid())
	{
		UMaterialInterface* Translucent = LoadObject<UMaterialInterface>(nullptr, EntityEffectMaterialPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
		bEffectTranslucent = Translucent != nullptr;
		EffectMaterial.Reset(Translucent ? Translucent : LoadObject<UMaterialInterface>(nullptr, EntityMaterialPath, nullptr, LOAD_NoWarn | LOAD_Quiet));
	}
	return EffectMaterial.IsValid();
}

UGeoEntitySubsystem::FVisual::FEffectVisual UGeoEntitySubsystem::CreateEffectVisual(AActor* Actor, int32 Capacity, uint32 Seed)
{
	FVisual::FEffectVisual Effect;
	Effect.Emitter = GeoWorld::Models::FPuffEmitter(static_cast<size_t>(FMath::Max(1, Capacity)), Seed);
	if (!Actor || !EnsureEffectAssets()) { return Effect; }
	USceneComponent* Root = Actor->GetRootComponent();
	for (int32 Index = 0; Index < Capacity; ++Index)
	{
		UStaticMeshComponent* Puff = NewObject<UStaticMeshComponent>(Actor);
		Puff->SetMobility(EComponentMobility::Movable);
		Puff->SetStaticMesh(SphereMesh.Get());
		Puff->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Puff->SetCastShadow(false);
		// La posizione la decide lo sbuffo (nel mondo), non l'attore.
		Puff->SetUsingAbsoluteLocation(true);
		Puff->SetUsingAbsoluteRotation(true);
		Puff->SetUsingAbsoluteScale(true);
		UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(EffectMaterial.Get(), Actor);
		Puff->SetMaterial(0, Material);
		Puff->SetVisibility(false);
		if (Root) { Puff->SetupAttachment(Root); }
		Puff->RegisterComponent();
		Effect.Components.Add(Puff);
		Effect.Materials.Add(Material);
	}
	return Effect;
}

bool UGeoEntitySubsystem::StepEffectVisual(FVisual::FEffectVisual& Effect, const GeoWorld::Models::FPuffSettings& InSettings, const double Source[3],
	const double Up[3], const double Wind[3], double DeltaSeconds, bool bEmit, double GlowScale)
{
	UWorld* World = GetWorld();
	const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	if (!Georeference) { return false; }
	const GeoWorld::Models::FPuffSettings Settings = GeoWorld::Models::FitPuffsToCapacity(InSettings, static_cast<size_t>(FMath::Max(1, Effect.Components.Num())));
	GeoWorld::Models::StepPuffs(Effect.Emitter, Settings, Source, Up, Wind, DeltaSeconds, bEmit);
	const FGeoreferenceSnapshot Snapshot = Georeference->GetSnapshot();
	const FLinearColor Colour(static_cast<float>(Settings.Colour[0]), static_cast<float>(Settings.Colour[1]), static_cast<float>(Settings.Colour[2]));
	bool bAlive = false;
	for (int32 Index = 0; Index < Effect.Components.Num() && static_cast<size_t>(Index) < Effect.Emitter.Puffs.size(); ++Index)
	{
		UStaticMeshComponent* Puff = Effect.Components[Index].Get();
		UMaterialInstanceDynamic* Material = Effect.Materials.IsValidIndex(Index) ? Effect.Materials[Index].Get() : nullptr;
		if (!Puff) { continue; }
		const GeoWorld::Models::FPuff& State = Effect.Emitter.Puffs[static_cast<size_t>(Index)];
		const double Opacity = State.bAlive ? GeoWorld::Models::PuffOpacity(State, Settings) : 0.0;
		// Senza il materiale traslucido le sfere sono opache: si mostrano solo quelle ben visibili.
		const bool bShow = State.bAlive && Opacity > (bEffectTranslucent ? 0.005 : 0.15);
		bAlive = bAlive || State.bAlive;
		if (Puff->IsVisible() != bShow) { Puff->SetVisibility(bShow); }
		if (!bShow) { continue; }
		const Core::FUnrealPos Where = Snapshot.Georeference.EcefToUnreal(Core::FEcef{ State.Position[0], State.Position[1], State.Position[2] });
		// La sfera del motore e' larga 1 m a scala 1: la scala e' il diametro in metri.
		Puff->SetWorldLocation(FVector(Where.X, Where.Y, Where.Z));
		Puff->SetWorldScale3D(FVector(GeoWorld::Models::PuffSize(State, Settings)));
		if (!Material) { continue; }
		if (bEffectTranslucent)
		{
			Material->SetVectorParameterValue(TEXT("Colour"), Colour);
			Material->SetScalarParameterValue(TEXT("Opacity"), static_cast<float>(Opacity));
			Material->SetScalarParameterValue(TEXT("Glow"), static_cast<float>(Settings.Glow * GlowScale));
		}
		else
		{
			Material->SetVectorParameterValue(TEXT("Color"), Colour);
		}
	}
	return bAlive;
}

namespace
{
	/** Il vento di riferimento del meteo nell'ECEF, in un punto (dagli assi locali nord, est). */
	Core::FEcef EntityReferenceWind(const UWorld* World, const Core::FEcef& Where)
	{
		const UGeoWeatherSubsystem* Weather = World ? World->GetSubsystem<UGeoWeatherSubsystem>() : nullptr;
		if (!Weather) { return Core::FEcef{}; }
		const GeoWorld::Weather::FWind Reference = Weather->GetReferenceWind();
		double North = 0.0, East = 0.0;
		Reference.Toward(North, East);
		const Core::FGeodetic G = Core::EcefToGeodetic(Where);
		const Core::FEcef EastAxis{ -std::sin(G.LonRad), std::cos(G.LonRad), 0.0 };
		const Core::FEcef NorthAxis{ -std::sin(G.LatRad) * std::cos(G.LonRad), -std::sin(G.LatRad) * std::sin(G.LonRad), std::cos(G.LatRad) };
		return (EastAxis * East + NorthAxis * North) * Reference.SpeedMs;
	}

	/** La luce propria (fuoco, luci) va scalata con la luce della scena: di giorno 20 sarebbe niente. */
	double EntityGlowScale(const UWorld* World)
	{
		const UGeoSkySubsystem* Sky = World ? World->GetSubsystem<UGeoSkySubsystem>() : nullptr;
		return Sky ? FMath::Max(1.0, Sky->GetSceneLux() / (GeoWorld::Models::ThermalConstants::Pi * 20.0)) : 1.0;
	}
}

void UGeoEntitySubsystem::UpdateEffects(FVisual& Visual, const FEntityRecord& Record, const GeoWorld::Models::FDamageLook& Look, double Now, double DeltaSeconds)
{
	AActor* Actor = Visual.Actor.Get();
	if (!Actor || !Visual.Damage.IsValid()) { return; }
	if (!Look.bSmoke && !Look.bFire && Visual.Effects.Num() == 0) { return; }
	UWorld* World = GetWorld();
	// Gli emettitori, una volta: uno per punto del fumo e uno per punto del fuoco, ognuno con le sue sfere.
	if (Visual.Effects.Num() == 0)
	{
		const uint32 Seed = static_cast<uint32>(GetTypeHash(Record.Key));
		for (int32 Point = 0; Point < static_cast<int32>(Visual.Damage->SmokePoints.size()); ++Point)
		{
			FVisual::FEffectVisual& Effect = Visual.Effects.Add_GetRef(CreateEffectVisual(Actor, EntitySmokePuffs, Seed + static_cast<uint32>(Point) * 2u));
			Effect.Point = Point;
		}
		for (int32 Point = 0; Point < static_cast<int32>(Visual.Damage->FirePoints.size()); ++Point)
		{
			FVisual::FEffectVisual& Effect = Visual.Effects.Add_GetRef(CreateEffectVisual(Actor, EntityFirePuffs, Seed + static_cast<uint32>(Point) * 2u + 1u));
			Effect.Point = Point;
			Effect.bFire = true;
		}
	}
	GeoWorld::Models::FAffine RootToWorld;
	if (!RootToEcef(Record, Visual, Now, RootToWorld)) { return; }
	const Core::FEcef RootPoint{ RootToWorld.T[0], RootToWorld.T[1], RootToWorld.T[2] };
	const Core::FEcef Up = EntityGeodeticUp(RootPoint);
	const Core::FEcef Wind = EntityReferenceWind(World, RootPoint);
	const double UpArray[3] = { Up.X, Up.Y, Up.Z }, WindArray[3] = { Wind.X, Wind.Y, Wind.Z };
	const double GlowScale = EntityGlowScale(World);
	bool bAnyAlive = false;
	for (FVisual::FEffectVisual& Effect : Visual.Effects)
	{
		const std::vector<std::array<double, 3>>& Points = Effect.bFire ? Visual.Damage->FirePoints : Visual.Damage->SmokePoints;
		if (static_cast<size_t>(Effect.Point) >= Points.size()) { continue; }
		double Source[3];
		const double Local[3] = { Points[static_cast<size_t>(Effect.Point)][0], Points[static_cast<size_t>(Effect.Point)][1], Points[static_cast<size_t>(Effect.Point)][2] };
		RootToWorld.ApplyPoint(Local, Source);
		const GeoWorld::Models::FPuffSettings Settings = Effect.bFire ? GeoWorld::Models::FireSettings(Visual.ExtentM)
			: GeoWorld::Models::SmokeSettings(Look.SmokeAmount, Visual.ExtentM);
		bAnyAlive = StepEffectVisual(Effect, Settings, Source, UpArray, WindArray, DeltaSeconds, Effect.bFire ? Look.bFire : Look.bSmoke, GlowScale) || bAnyAlive;
	}
	// Spento tutto e niente piu' da emettere: via le sfere.
	if (!bAnyAlive && !Look.bSmoke && !Look.bFire)
	{
		for (FVisual::FEffectVisual& Effect : Visual.Effects)
		{
			for (const TWeakObjectPtr<UStaticMeshComponent>& Puff : Effect.Components) { if (Puff.IsValid()) { Puff->DestroyComponent(); } }
		}
		Visual.Effects.Reset();
	}
}

void UGeoEntitySubsystem::UpdateMotionEffects(FVisual& Visual, const FEntityRecord& Record, double Now, double DeltaSeconds)
{
	AActor* Actor = Visual.Actor.Get();
	if (!Actor) { return; }
	const auto Clear = [&Visual]()
	{
		for (FVisual::FEffectVisual& Effect : Visual.MotionEffects)
		{
			for (const TWeakObjectPtr<UStaticMeshComponent>& Puff : Effect.Components) { if (Puff.IsValid()) { Puff->DestroyComponent(); } }
		}
		Visual.MotionEffects.Reset();
	};
	if (!bMotionEffects) { Clear(); return; }
	UWorld* World = GetWorld();
	const FThermalTrack* Track = ThermalTracks.Find(Record.Key);
	const double GroundSpeed = Track ? Track->Inputs.GroundSpeed : 0.0;
	const double AirSpeed = Track ? Track->Inputs.AirSpeed : 0.0;
	const double AirC = Track ? Track->Environment.AirK - GeoWorld::Models::ThermalConstants::ZeroCelsiusK : 15.0;
	const bool bAlive = CurrentDamageLook(Record, Now).Level < GeoWorld::Models::DamageDestroyed;
	const bool bEngine = bAlive && IsEngineOn(Record);
	const double* Min = Visual.BoundsMin;
	const double* Max = Visual.BoundsMax;
	const double Height = Max[2] - Min[2], Length = Max[0] - Min[0];
	double Wetness = 0.0;
	if (const UGeoWeatherSubsystem* Weather = World ? World->GetSubsystem<UGeoWeatherSubsystem>() : nullptr) { Wetness = Weather->GetGround().GetWetness(); }

	// Che cosa vuole questo dominio: il tipo di effetto, il punto (nell'attore), se emette adesso, le impostazioni.
	struct FWant { uint8 Kind; double Point[3]; bool bEmit; int32 Capacity; GeoWorld::Models::FPuffSettings Settings; };
	TArray<FWant, TInlineAllocator<4>> Wants;
	if (Record.Kind.Kind == 1 && Record.Kind.Domain == 1)
	{
		Wants.Add(FWant{ 0, { Min[0], 0.3 * Max[1], Min[2] + 0.25 * Height }, bEngine, 10, GeoWorld::Models::ExhaustSettings(Visual.ExtentM) });
		const GeoWorld::Models::FPuffSettings Dust = GeoWorld::Models::DustSettings(GroundSpeed, Visual.ExtentM, Wetness);
		for (const double Side : { -0.8, 0.8 }) { Wants.Add(FWant{ 1, { Min[0], Side * Max[1], Min[2] }, bAlive && Dust.Rate > 0.0, 14, Dust }); }
	}
	else if (Record.Kind.Kind == 1 && Record.Kind.Domain == 2)
	{
		const bool bTrail = bEngine && AirSpeed > 80.0 && GeoWorld::Models::ContrailForms(AirC);
		for (const double Side : { -0.3, 0.3 })
		{
			Wants.Add(FWant{ 2, { Min[0] + 0.25 * Length, Side * Max[1], 0.5 * (Min[2] + Max[2]) }, bTrail, 40, GeoWorld::Models::ContrailSettings(Visual.ExtentM) });
		}
	}
	else if (Record.Kind.Kind == 1 && Record.Kind.Domain == 3)
	{
		const GeoWorld::Models::FPuffSettings Wake = GeoWorld::Models::WakeSettings(GroundSpeed, Visual.ExtentM);
		Wants.Add(FWant{ 3, { Min[0], 0.0, Min[2] + 0.1 * Height }, Wake.Rate > 0.0, 24, Wake });
	}
	bool bAnyEmit = false;
	for (const FWant& Want : Wants) { bAnyEmit = bAnyEmit || Want.bEmit; }
	if (Visual.MotionEffects.Num() == 0)
	{
		if (!bAnyEmit) { return; }
		const uint32 Seed = static_cast<uint32>(GetTypeHash(Record.Key)) ^ 0x5bd1e995u;
		for (int32 Index = 0; Index < Wants.Num(); ++Index)
		{
			FVisual::FEffectVisual& Effect = Visual.MotionEffects.Add_GetRef(CreateEffectVisual(Actor, Wants[Index].Capacity, Seed + static_cast<uint32>(Index)));
			Effect.Point = Index;
			Effect.MotionKind = Wants[Index].Kind;
		}
	}
	GeoWorld::Models::FAffine RootToWorld;
	if (!RootToEcef(Record, Visual, Now, RootToWorld)) { return; }
	const Core::FEcef RootPoint{ RootToWorld.T[0], RootToWorld.T[1], RootToWorld.T[2] };
	const Core::FEcef Up = EntityGeodeticUp(RootPoint);
	const Core::FEcef Wind = EntityReferenceWind(World, RootPoint);
	const double UpArray[3] = { Up.X, Up.Y, Up.Z }, WindArray[3] = { Wind.X, Wind.Y, Wind.Z };
	bool bAnyAlive = false;
	for (FVisual::FEffectVisual& Effect : Visual.MotionEffects)
	{
		if (!Wants.IsValidIndex(Effect.Point)) { continue; }
		const FWant& Want = Wants[Effect.Point];
		double Source[3];
		RootToWorld.ApplyPoint(Want.Point, Source);
		bAnyAlive = StepEffectVisual(Effect, Want.Settings, Source, UpArray, WindArray, DeltaSeconds, Want.bEmit, 1.0) || bAnyAlive;
	}
	if (!bAnyAlive && !bAnyEmit) { Clear(); }
}

void UGeoEntitySubsystem::SpawnDebris(const FEntityRecord& Record, FVisual& Visual, double Now)
{
	if (!Visual.Damage.IsValid() || !Visual.FileModel.IsValid() || !Visual.FileModel->Rig.IsValid()) { return; }
	UWorld* World = GetWorld();
	if (!World) { return; }
	const GeoWorld::Models::FModelRig& Rig = *Visual.FileModel->Rig;
	// Gia' volate via (l'attore e' stato rifatto): si nascondono e basta.
	const bool bAlready = DebrisSpawned.Contains(Record.Key);
	GeoWorld::Models::FAffine RootToWorld;
	if (!RootToEcef(Record, Visual, Now, RootToWorld)) { return; }
	const Core::FEcef Velocity = Registry.PoseAt(Record, Now).Velocity;
	const Core::FEcef RootPoint{ RootToWorld.T[0], RootToWorld.T[1], RootToWorld.T[2] };
	const Core::FEcef Up = EntityGeodeticUp(RootPoint);
	const Core::FGeodetic RootWhere = Core::EcefToGeodetic(RootPoint);
	double Ground = RootWhere.HeightM;
	UGeoPositionHudSubsystem::GroundHeightAt(World, RootWhere.LonRad / Core::DegToRad, RootWhere.LatRad / Core::DegToRad, Ground);
	for (const int32 Part : Visual.Damage->Detach)
	{
		if (!Visual.Parts.IsValidIndex(Part) || !Visual.Parts[Part].IsValid()) { continue; }
		USceneComponent* Source = Visual.Parts[Part].Get();
		Source->SetVisibility(false, true);
		Visual.HiddenParts.AddUnique(Part);
		if (bAlready) { continue; }
		if (!DebrisActor.IsValid())
		{
			FActorSpawnParameters Parameters;
			Parameters.ObjectFlags |= RF_Transient;
			AActor* Holder = World->SpawnActor<AActor>(AActor::StaticClass(), Parameters);
			if (!Holder) { return; }
			USceneComponent* HolderRoot = NewObject<USceneComponent>(Holder, TEXT("Root"));
			Holder->SetRootComponent(HolderRoot);
			HolderRoot->RegisterComponent();
#if WITH_EDITOR
			Holder->SetActorLabel(TEXT("Detriti delle entita'"));
#endif
			DebrisActor = Holder;
		}
		AActor* Holder = DebrisActor.Get();
		// Il pezzo: la mesh della parte (e quelle delle sue figlie attaccate sotto, come nel modello).
		UStaticMeshComponent* Piece = NewObject<UStaticMeshComponent>(Holder);
		Piece->SetMobility(EComponentMobility::Movable);
		Piece->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Piece->SetUsingAbsoluteLocation(true);
		Piece->SetUsingAbsoluteRotation(true);
		Piece->SetUsingAbsoluteScale(true);
		if (const UStaticMeshComponent* SourceMesh = Cast<UStaticMeshComponent>(Source))
		{
			Piece->SetStaticMesh(SourceMesh->GetStaticMesh());
			for (int32 Slot = 0; Slot < SourceMesh->GetNumMaterials(); ++Slot) { Piece->SetMaterial(Slot, SourceMesh->GetMaterial(Slot)); }
		}
		Piece->SetupAttachment(Holder->GetRootComponent());
		// Il rig e' in metri: la scala del pezzo e' quella di "Modello".
		Piece->SetWorldScale3D(FVector(Units::MetersToUu));
		Piece->RegisterComponent();
		TFunction<void(int32, USceneComponent*)> AddChildren = [&](int32 ParentPart, USceneComponent* ParentComponent)
		{
			for (int32 Child = 0; Child < static_cast<int32>(Rig.Parts.size()); ++Child)
			{
				if (Rig.Parts[static_cast<size_t>(Child)].Parent != ParentPart || !Visual.Parts.IsValidIndex(Child)) { continue; }
				UStaticMeshComponent* ChildPiece = NewObject<UStaticMeshComponent>(Holder);
				ChildPiece->SetMobility(EComponentMobility::Movable);
				ChildPiece->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				if (const UStaticMeshComponent* ChildMesh = Cast<UStaticMeshComponent>(Visual.Parts[Child].Get()))
				{
					ChildPiece->SetStaticMesh(ChildMesh->GetStaticMesh());
					for (int32 Slot = 0; Slot < ChildMesh->GetNumMaterials(); ++Slot) { ChildPiece->SetMaterial(Slot, ChildMesh->GetMaterial(Slot)); }
				}
				ChildPiece->SetupAttachment(ParentComponent);
				ChildPiece->SetRelativeTransform(AffineToTransform(GeoWorld::Models::PartTransform(Rig.Parts[static_cast<size_t>(Child)], Visual.RigState, static_cast<size_t>(Child))));
				ChildPiece->RegisterComponent();
				AddChildren(Child, ChildPiece);
			}
		};
		AddChildren(Part, Piece);

		// La fisica: dove sta la parte adesso, la velocita' dell'entita' piu' un salto in su e un po' di lato, e una rotazione a caso.
		const GeoWorld::Models::FAffine PartWorld = RootToWorld * GeoWorld::Models::PartToRoot(Rig, Visual.RigState, Part);
		FDebrisVisual Flying;
		for (int32 I = 0; I < 3; ++I) { Flying.Physics.Position[I] = PartWorld.T[I]; }
		for (int32 A = 0; A < 3; ++A)
		{
			const double Length = FMath::Sqrt(PartWorld.M[0][A] * PartWorld.M[0][A] + PartWorld.M[1][A] * PartWorld.M[1][A] + PartWorld.M[2][A] * PartWorld.M[2][A]);
			for (int32 I = 0; I < 3; ++I) { Flying.Physics.Axes[I][A] = Length > 1e-9 ? PartWorld.M[I][A] / Length : (I == A ? 1.0 : 0.0); }
		}
		const Core::FEcef Side{ FMath::FRandRange(-3.0, 3.0), FMath::FRandRange(-3.0, 3.0), FMath::FRandRange(-3.0, 3.0) };
		const Core::FEcef Launch = Velocity + Up * FMath::FRandRange(9.0, 14.0) + (Side - Up * Side.Dot(Up));
		Flying.Physics.Velocity[0] = Launch.X;
		Flying.Physics.Velocity[1] = Launch.Y;
		Flying.Physics.Velocity[2] = Launch.Z;
		for (double& W : Flying.Physics.Spin) { W = FMath::FRandRange(-2.5, 2.5); }
		Flying.Component = Piece;
		Flying.FallbackGroundM = Ground;
		Debris.Add(Flying);
		if (Debris.Num() > EntityMaxDebris)
		{
			if (UStaticMeshComponent* Oldest = Debris[0].Component.Get()) { Oldest->DestroyComponent(); }
			Debris.RemoveAt(0);
		}
	}
	DebrisSpawned.Add(Record.Key);
}

void UGeoEntitySubsystem::UpdateDebris(double DeltaSeconds)
{
	if (Debris.Num() == 0) { return; }
	UWorld* World = GetWorld();
	const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	if (!Georeference) { return; }
	const FGeoreferenceSnapshot Snapshot = Georeference->GetSnapshot();
	const auto ToUnreal = [&Snapshot](const Core::FEcef& P)
	{
		const Core::FUnrealPos U = Snapshot.Georeference.EcefToUnreal(P);
		return FVector(U.X, U.Y, U.Z);
	};
	const Entities::FGroundSampler Ground = [World](double LatDeg, double LonDeg, double& OutHeight) { return UGeoPositionHudSubsystem::GroundHeightAt(World, LonDeg, LatDeg, OutHeight); };
	for (int32 Index = Debris.Num() - 1; Index >= 0; --Index)
	{
		FDebrisVisual& Flying = Debris[Index];
		UStaticMeshComponent* Piece = Flying.Component.Get();
		Flying.Life += DeltaSeconds;
		if (!Piece || Flying.Life > EntityDebrisLifeS)
		{
			if (Piece) { Piece->DestroyComponent(); }
			Debris.RemoveAt(Index);
			continue;
		}
		const Core::FEcef Before{ Flying.Physics.Position[0], Flying.Physics.Position[1], Flying.Physics.Position[2] };
		const Core::FEcef Up = EntityGeodeticUp(Before);
		double Above = 0.0;
		if (!Entities::HeightAboveTerrain(Before, Ground, Above)) { Above = Core::EcefToGeodetic(Before).HeightM - Flying.FallbackGroundM; }
		const double UpArray[3] = { Up.X, Up.Y, Up.Z };
		// Il punto piu' basso del pezzo e' un po' sotto la sua origine: mezzo metro.
		GeoWorld::Models::StepDebris(Flying.Physics, UpArray, Above - 0.5, DeltaSeconds);
		const Core::FEcef Now{ Flying.Physics.Position[0], Flying.Physics.Position[1], Flying.Physics.Position[2] };
		const FVector Location = ToUnreal(Now);
		FVector Axes[3];
		for (int32 A = 0; A < 3; ++A)
		{
			const Core::FEcef Tip = Now + Core::FEcef{ Flying.Physics.Axes[0][A], Flying.Physics.Axes[1][A], Flying.Physics.Axes[2][A] };
			Axes[A] = (ToUnreal(Tip) - Location).GetSafeNormal();
		}
		const FMatrix Rotation(FPlane(Axes[0], 0.0), FPlane(Axes[1], 0.0), FPlane(Axes[2], 0.0), FPlane(0.0, 0.0, 0.0, 1.0));
		Piece->SetWorldLocationAndRotation(Location, Rotation.ToQuat());
	}
}

void UGeoEntitySubsystem::DestroyAllDebris()
{
	for (FDebrisVisual& Flying : Debris)
	{
		if (UStaticMeshComponent* Piece = Flying.Component.Get()) { Piece->DestroyComponent(); }
	}
	Debris.Reset();
	if (AActor* Holder = DebrisActor.Get()) { Holder->Destroy(); }
	DebrisActor.Reset();
}

bool UGeoEntitySubsystem::SetEntityDamageLevel(const FString& Who, int32 Level, FString& OutMessage)
{
	FEntityKey Key;
	FString Label;
	if (!FindRecordKey(Who, Key, Label))
	{
		OutMessage = FString::Printf(TEXT("'%s': nessuna entita' con questo nome"), *Who);
		return false;
	}
	const FEntityRecord* Record = Registry.Find(Key);
	const FVisual* Visual = Visuals.Find(Key);
	GeoWorld::Models::FDamageState& State = DamageStates.FindOrAdd(Key);
	const bool bRig = Visual && Visual->FileModel.IsValid() && Visual->FileModel->Rig.IsValid();
	GeoWorld::Models::InitDamage(State, bRig ? Visual->FileModel->Rig->Parts.size() : 1);
	if (Level < 0)
	{
		GeoWorld::Models::RepairDamage(State);
		DebrisSpawned.Remove(Key);
		const int32 Protocol = Record ? static_cast<int32>(Record->Appearance.Damage) : 0;
		OutMessage = Protocol > 0 ? FString::Printf(TEXT("%s: riparata (ma il protocollo dice ancora danno %s)"), *Label, UTF8_TO_TCHAR(GeoWorld::Models::DamageLevelName(Protocol)))
			: FString::Printf(TEXT("%s: riparata"), *Label);
		return true;
	}
	GeoWorld::Models::SetDamageLevel(State, Level, FPlatformTime::Seconds());
	OutMessage = FString::Printf(TEXT("%s: danno %s"), *Label, UTF8_TO_TCHAR(GeoWorld::Models::DamageLevelName(State.Level)));
	return true;
}

bool UGeoEntitySubsystem::HitEntity(const FString& Who, const FString& Part, double EnergyJ, FString& OutMessage)
{
	FEntityKey Key;
	FString Label;
	if (!FindRecordKey(Who, Key, Label))
	{
		OutMessage = FString::Printf(TEXT("'%s': nessuna entita' con questo nome"), *Who);
		return false;
	}
	int32 PartIndex = 0;
	const FVisual* Visual = Visuals.Find(Key);
	if (!Part.IsEmpty() && Visual && Visual->FileModel.IsValid() && Visual->FileModel->Rig.IsValid())
	{
		PartIndex = GeoWorld::Models::FindPartByName(*Visual->FileModel->Rig, std::string(TCHAR_TO_UTF8(*Part)));
		if (PartIndex < 0)
		{
			OutMessage = FString::Printf(TEXT("%s: nessuna parte '%s' (geo.Entities.Dof %s per l'elenco)"), *Label, *Part, *Who);
			return false;
		}
	}
	ApplyDamage(Key, PartIndex, EnergyJ, FPlatformTime::Seconds());
	const GeoWorld::Models::FDamageState* State = DamageStates.Find(Key);
	OutMessage = FString::Printf(TEXT("%s: colpo di %.0f kJ, danno %s"), *Label, EnergyJ / 1000.0,
		UTF8_TO_TCHAR(GeoWorld::Models::DamageLevelName(State ? State->Level : 0)));
	return true;
}

bool UGeoEntitySubsystem::DescribeEntityDamage(const FString& Who, TArray<FString>& OutLines) const
{
	FEntityKey Key;
	FString Label;
	if (!FindRecordKey(Who, Key, Label))
	{
		OutLines.Add(FString::Printf(TEXT("'%s': nessuna entita' con questo nome"), *Who));
		return false;
	}
	const FEntityRecord* Record = Registry.Find(Key);
	if (!Record) { return false; }
	const double Now = FPlatformTime::Seconds();
	const GeoWorld::Models::FDamageLook Look = CurrentDamageLook(*Record, Now);
	const GeoWorld::Models::FDamageState* State = DamageStates.Find(Key);
	const FVisual* Visual = Visuals.Find(Key);
	OutLines.Add(FString::Printf(TEXT("%s: danno %s (protocollo %s, nostro %s)%s%s"), *Label, UTF8_TO_TCHAR(GeoWorld::Models::DamageLevelName(Look.Level)),
		UTF8_TO_TCHAR(GeoWorld::Models::DamageLevelName(static_cast<int32>(Record->Appearance.Damage))),
		UTF8_TO_TCHAR(GeoWorld::Models::DamageLevelName(State ? State->Level : 0)), Look.bSmoke ? TEXT(", fumo") : TEXT(""), Look.bFire ? TEXT(", FUOCO") : TEXT("")));
	double Toughness = Visual && Visual->Damage.IsValid() ? Visual->Damage->ToughnessJ : 0.0;
	if (Toughness <= 0.0) { Toughness = MassOf(*Record, Visual) * EntityToughnessPerKg; }
	OutLines.Add(FString::Printf(TEXT("  robustezza %.0f kJ per parte, massa %.0f kg"), Toughness / 1000.0, MassOf(*Record, Visual)));
	const GeoWorld::Models::FModelRig* Rig = Visual && Visual->FileModel.IsValid() && Visual->FileModel->Rig.IsValid() ? Visual->FileModel->Rig.Get() : nullptr;
	if (State)
	{
		for (size_t Part = 0; Part < State->Health.size(); ++Part)
		{
			if (State->Health[Part] >= 1.0) { continue; }
			const FString Name = Rig && Part < Rig->Parts.size() ? ToFString(Rig->Parts[Part].Name) : FString::Printf(TEXT("parte %d"), static_cast<int32>(Part));
			OutLines.Add(FString::Printf(TEXT("  %s: salute %.2f (1 integra, 0 distrutta)"), *Name, State->Health[Part]));
		}
	}
	if (Visual && Visual->Damage.IsValid())
	{
		const GeoWorld::Models::FDamageModel& Model = *Visual->Damage;
		FString Switch = TEXT("nessuno (l'entita' si annerisce soltanto)");
		if (Rig && Model.Switch >= 0 && static_cast<size_t>(Model.Switch) < Rig->Switches.size())
		{
			Switch = FString::Printf(TEXT("'%s', maschere %d %d %d %d"), *ToFString(Rig->Switches[static_cast<size_t>(Model.Switch)].Name),
				Model.Masks[0], Model.Masks[1], Model.Masks[2], Model.Masks[3]);
		}
		FString Detach;
		for (const int32 Part : Model.Detach) { Detach += (Detach.IsEmpty() ? TEXT("") : TEXT(", ")) + (Rig ? ToFString(Rig->Parts[static_cast<size_t>(Part)].Name) : FString()); }
		OutLines.Add(FString::Printf(TEXT("  switch del danno: %s; volano via: %s; %d punti di fumo, %d di fuoco; brucia %.0f minuti%s"), *Switch,
			Detach.IsEmpty() ? TEXT("niente") : *Detach, static_cast<int32>(Model.SmokePoints.size()), static_cast<int32>(Model.FirePoints.size()), Model.BurnMinutes,
			Model.bFromDescriptor ? TEXT(" (dal descrittore)") : TEXT(" (di serie)")));
		for (const std::string& Warning : Model.Warnings) { OutLines.Add(TEXT("  avviso: ") + ToFString(Warning)); }
	}
	return true;
}

// ============================================================================
//  Le luci e la visibilita' da lontano (docs/modelli-design.md, sezione 18)
// ============================================================================

void UGeoEntitySubsystem::UpdateLights(double Now)
{
	UWorld* World = GetWorld();
	const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	FVector Camera = FVector::ZeroVector;
	if (!Georeference || !Georeference->GetActiveViewLocation(Camera)) { return; }
	// Il campo visivo verticale e le righe dello schermo: quelli del Play, se c'e' (se no 60 gradi su 1080).
	double FovDeg = 60.0, ViewportPx = 1080.0;
	double HorizontalFov = 90.0;
	bool bHaveCamera = false;
	if (APlayerController* Controller = World->GetFirstPlayerController())
	{
		if (Controller->PlayerCameraManager) { HorizontalFov = Controller->PlayerCameraManager->GetFOVAngle(); bHaveCamera = true; }
	}
	if (GEngine && GEngine->GameViewport && GEngine->GameViewport->Viewport)
	{
		const FIntPoint Size = GEngine->GameViewport->Viewport->GetSizeXY();
		if (Size.X > 0 && Size.Y > 0)
		{
			ViewportPx = Size.Y;
			if (bHaveCamera)
			{
				const double HalfTan = FMath::Tan(FMath::DegreesToRadians(0.5 * HorizontalFov)) * static_cast<double>(Size.Y) / static_cast<double>(Size.X);
				FovDeg = FMath::RadiansToDegrees(2.0 * FMath::Atan(HalfTan));
			}
		}
	}
	// La notte: il sole sotto i -3 gradi.
	bool bNight = false;
	if (const UGeoSkySubsystem* Sky = World->GetSubsystem<UGeoSkySubsystem>())
	{
		bNight = Sky->IsEnabled() && Sky->GetState().bValid && Sky->GetState().Bodies.SunTrue.AltitudeDeg < -3.0;
	}
	const double GlowScale = EntityGlowScale(World);
	const bool bAssets = EnsureEffectAssets();
	ActiveSpots = 0;
	for (TPair<FEntityKey, FVisual>& Pair : Visuals)
	{
		FVisual& Visual = Pair.Value;
		AActor* Actor = Visual.Actor.Get();
		const FEntityRecord* Record = Registry.Find(Pair.Key);
		if (!Actor || !Record || !bAssets) { continue; }
		USceneComponent* Root = Actor->GetRootComponent();
		const double DistanceM = FVector::Dist(Actor->GetActorLocation(), Camera) * Units::UuToMeters;

		// Da lontano: sotto i 3 pixel un puntino del colore della fazione, di 3 pixel.
		const bool bFar = GeoWorld::Models::ProjectedPixels(Visual.ExtentM, DistanceM, FovDeg, ViewportPx) < 3.0;
		if (bFar && !Visual.FarDot.IsValid())
		{
			UStaticMeshComponent* Dot = NewObject<UStaticMeshComponent>(Actor);
			Dot->SetMobility(EComponentMobility::Movable);
			Dot->SetStaticMesh(SphereMesh.Get());
			Dot->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Dot->SetCastShadow(false);
			if (UMaterialInterface* Faction = MaterialFor(Record->Force, Visual.bFallback)) { Dot->SetMaterial(0, Faction); }
			if (Root) { Dot->SetupAttachment(Root); }
			Dot->SetRelativeLocation(FVector(0.0, 0.0, 0.5 * (Visual.BoundsMin[2] + Visual.BoundsMax[2])) * Units::MetersToUu);
			Dot->RegisterComponent();
			Visual.FarDot = Dot;
		}
		if (UStaticMeshComponent* Dot = Visual.FarDot.Get())
		{
			if (Dot->IsVisible() != bFar) { Dot->SetVisibility(bFar); }
			if (bFar) { Dot->SetRelativeScale3D(FVector(GeoWorld::Models::MinimumPixelDiameter(DistanceM, FovDeg, ViewportPx, 3.0))); }
		}

		// Le luci: che cosa e' acceso (il protocollo, o la notte), e i lampeggi.
		const GeoWorld::Models::FLightModel* Lights = Visual.Lights.Get();
		if (!Lights) { continue; }
		GeoWorld::Models::FLightSwitches LightGroups;
		if (Record->bAppearanceKnown)
		{
			const FEntityAppearance& A = Record->Appearance;
			LightGroups.bNavigation = A.bNavLights;
			LightGroups.bAntiCollision = A.bAntiCollision;
			LightGroups.bLanding = A.bLandingLights;
			LightGroups.bHead = A.bHeadLights;
			LightGroups.bTail = A.bTailLights;
			LightGroups.bBrake = A.bBrakeLights;
		}
		else
		{
			const FThermalTrack* Track = ThermalTracks.Find(Pair.Key);
			const double HeightM = Core::EcefToGeodetic(Registry.PoseAt(*Record, Now).Position).HeightM;
			const bool bLowSlow = Record->Kind.Domain == 2 && HeightM < 1500.0 && (!Track || Track->Inputs.AirSpeed < 90.0);
			LightGroups = GeoWorld::Models::NightLightSwitches(bNight, bLowSlow);
		}
		// Distrutta: buio.
		const bool bDark = !bEntityLights || CurrentDamageLook(*Record, Now).Level >= GeoWorld::Models::DamageDestroyed;
		const int32 Count = static_cast<int32>(Lights->Lights.size());
		for (int32 Index = Visual.LightDots.Num(); Index < Count; ++Index)
		{
			// Un puntino per luce, attaccato all'attore (la posizione e' nella radice del modello, in metri).
			const GeoWorld::Models::FEntityLight& Light = Lights->Lights[static_cast<size_t>(Index)];
			UStaticMeshComponent* Dot = NewObject<UStaticMeshComponent>(Actor);
			Dot->SetMobility(EComponentMobility::Movable);
			Dot->SetStaticMesh(SphereMesh.Get());
			Dot->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Dot->SetCastShadow(false);
			UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(EffectMaterial.Get(), Actor);
			Dot->SetMaterial(0, Material);
			if (Root) { Dot->SetupAttachment(Root); }
			Dot->SetRelativeLocation(FVector(Light.Position[0], Light.Position[1], Light.Position[2]) * Units::MetersToUu);
			Dot->SetVisibility(false);
			Dot->RegisterComponent();
			Visual.LightDots.Add(Dot);
			Visual.LightMaterials.Add(Material);
			Visual.Spots.Add(nullptr);
		}
		const double MinimumM = GeoWorld::Models::MinimumPixelDiameter(DistanceM, FovDeg, ViewportPx, 2.5);
		for (int32 Index = 0; Index < Count && Index < Visual.LightDots.Num(); ++Index)
		{
			const GeoWorld::Models::FEntityLight& Light = Lights->Lights[static_cast<size_t>(Index)];
			const bool bOn = !bDark && GeoWorld::Models::IsLightOn(Light, LightGroups, Now);
			UStaticMeshComponent* Dot = Visual.LightDots[Index].Get();
			if (Dot)
			{
				if (Dot->IsVisible() != bOn) { Dot->SetVisibility(bOn); }
				if (bOn)
				{
					Dot->SetRelativeScale3D(FVector(FMath::Max(Light.Size, MinimumM)));
					if (UMaterialInstanceDynamic* Material = Visual.LightMaterials.IsValidIndex(Index) ? Visual.LightMaterials[Index].Get() : nullptr)
					{
						const FLinearColor Colour(static_cast<float>(Light.Colour[0]), static_cast<float>(Light.Colour[1]), static_cast<float>(Light.Colour[2]));
						if (bEffectTranslucent)
						{
							Material->SetVectorParameterValue(TEXT("Colour"), Colour);
							Material->SetScalarParameterValue(TEXT("Opacity"), 1.0f);
							Material->SetScalarParameterValue(TEXT("Glow"), static_cast<float>(30.0 * GlowScale));
						}
						else { Material->SetVectorParameterValue(TEXT("Color"), Colour); }
					}
				}
			}
			// I fari che illuminano davvero: di notte, vicini, al piu' dodici in tutto.
			if (!Light.bCastLight) { continue; }
			const bool bSpot = bOn && bNight && DistanceM < 600.0 && ActiveSpots < 12;
			USpotLightComponent* Spot = Visual.Spots.IsValidIndex(Index) ? Visual.Spots[Index].Get() : nullptr;
			if (bSpot && !Spot)
			{
				const bool bLanding = Light.Kind == GeoWorld::Models::ELightKind::Landing;
				Spot = NewObject<USpotLightComponent>(Actor);
				Spot->SetMobility(EComponentMobility::Movable);
				if (Root) { Spot->SetupAttachment(Root); }
				Spot->SetRelativeLocation(FVector(Light.Position[0], Light.Position[1], Light.Position[2]) * Units::MetersToUu);
				// In avanti, un poco in giu' (i fari guardano la strada, o la pista).
				Spot->SetRelativeRotation(FRotator(-4.0, 0.0, 0.0));
				Spot->SetIntensityUnits(ELightUnits::Candelas);
				Spot->SetIntensity(bLanding ? 200000.0f : 20000.0f);
				Spot->SetAttenuationRadius(static_cast<float>((bLanding ? 400.0 : 60.0) * Units::MetersToUu));
				Spot->SetOuterConeAngle(bLanding ? 20.0f : 35.0f);
				Spot->SetInnerConeAngle(bLanding ? 10.0f : 20.0f);
				Spot->SetLightColor(FLinearColor(static_cast<float>(Light.Colour[0]), static_cast<float>(Light.Colour[1]), static_cast<float>(Light.Colour[2])));
				Spot->SetCastShadows(false);
				Spot->RegisterComponent();
				if (Visual.Spots.IsValidIndex(Index)) { Visual.Spots[Index] = Spot; }
			}
			if (Spot && Spot->IsVisible() != bSpot) { Spot->SetVisibility(bSpot); }
			if (bSpot) { ++ActiveSpots; }
		}
	}
}

bool UGeoEntitySubsystem::DescribeEntityLights(const FString& Who, TArray<FString>& OutLines) const
{
	FString Label;
	const FVisual* Visual = FindVisual(Who, Label);
	if (!Visual || !Visual->Lights.IsValid())
	{
		OutLines.Add(FString::Printf(TEXT("'%s': nessuna entita' a schermo con questo nome"), *Who));
		return false;
	}
	const FEntityRecord* Record = nullptr;
	for (const TPair<FEntityKey, FVisual>& Pair : Visuals) { if (&Pair.Value == Visual) { Record = Registry.Find(Pair.Key); break; } }
	OutLines.Add(FString::Printf(TEXT("%s: %d luci (%s), le accende %s; %d fari di Unreal accesi in tutto"), *Label, static_cast<int32>(Visual->Lights->Lights.size()),
		Visual->Lights->bFromDescriptor ? TEXT("dal descrittore") : TEXT("di serie e del modello"),
		Record && Record->bAppearanceKnown ? TEXT("il protocollo") : TEXT("la notte"), ActiveSpots));
	for (int32 Index = 0; Index < static_cast<int32>(Visual->Lights->Lights.size()); ++Index)
	{
		const GeoWorld::Models::FEntityLight& Light = Visual->Lights->Lights[static_cast<size_t>(Index)];
		const bool bOn = Visual->LightDots.IsValidIndex(Index) && Visual->LightDots[Index].IsValid() && Visual->LightDots[Index]->IsVisible();
		OutLines.Add(FString::Printf(TEXT("  %s a %.1f %.1f %.1f m%s%s%s"), UTF8_TO_TCHAR(GeoWorld::Models::LightKindName(Light.Kind)), Light.Position[0], Light.Position[1],
			Light.Position[2], Light.FlashPeriod > 0.0 ? *FString::Printf(TEXT(", lampeggia ogni %.1f s"), Light.FlashPeriod) : TEXT(""),
			Light.bCastLight ? TEXT(", illumina") : TEXT(""), bOn ? TEXT(" - ACCESA") : TEXT("")));
	}
	for (const std::string& Warning : Visual->Lights->Warnings) { OutLines.Add(TEXT("  avviso: ") + ToFString(Warning)); }
	return true;
}
