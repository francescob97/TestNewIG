#include "GeoHlaSubsystem.h"

#include "GeoCoreModule.h"
#include "GeoEntitySettings.h"
#include "GeoEntitySubsystem.h"
#include "GeoHlaFederate.h"
#include "Geo/GeoUnits.h"
#include "Georeference/GeoreferenceSubsystem.h"
#include "Hla/RprFom.h"

#include "Camera/PlayerCameraManager.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"

using namespace GeoWorld;

namespace
{
	constexpr float HlaEventDrawS = 3.0f;
	constexpr double HlaDetonationRadiusM = 15.0;
	constexpr int32 HlaRecentEvents = 20;

	FString HlaKindText(const Entities::FEntityKind& Kind) { return UTF8_TO_TCHAR(Kind.Text().c_str()); }
}

bool UGeoHlaSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer)) { return false; }
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE || World->WorldType == EWorldType::Editor);
}

void UGeoHlaSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Collection.InitializeDependency<UGeoEntitySubsystem>();
	Collection.InitializeDependency<UGeoreferenceSubsystem>();
	// Chi siamo: lo stesso id, tipo e nome della pubblicazione DIS (le impostazioni sono quelle).
	const UGeoEntitySettings* Settings = GetDefault<UGeoEntitySettings>();
	Dis::FPublisher::FSettings& S = Publisher.GetSettings();
	S.Id.Site = static_cast<uint16>(FMath::Clamp(Settings->DisSite, 1, 65534));
	S.Id.Application = static_cast<uint16>(FMath::Clamp(Settings->DisApplication, 1, 65534));
	S.Id.Entity = static_cast<uint16>(FMath::Clamp(Settings->DisEntity, 1, 65534));
	Dis::ParseKindText(TCHAR_TO_UTF8(*Settings->DisPublishedKind), S.Kind);
	S.Marking = std::string(TCHAR_TO_UTF8(*Settings->DisMarking.Left(11)));
	const UWorld* World = GetWorld();
	if (Settings->bHlaJoinOnStart && World && World->IsGameWorld())
	{
		FString Error;
		if (!Join(Settings->HlaFederation, Settings->HlaFomModules, Settings->HlaConnect, Settings->HlaFederateName, Error))
		{
			UE_LOG(LogGeoWorld, Warning, TEXT("[GeoWorld] HLA: %s"), *Error);
		}
	}
}

void UGeoHlaSubsystem::Deinitialize()
{
	Leave();
	Super::Deinitialize();
}

TStatId UGeoHlaSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UGeoHlaSubsystem, STATGROUP_Tickables);
}

bool UGeoHlaSubsystem::IsRtiAvailable()
{
	return FGeoHlaSource::IsAvailable();
}

bool UGeoHlaSubsystem::Join(const FString& Federation, const FString& FomModules, const FString& Connect, const FString& FederateName, FString& OutError)
{
	UWorld* World = GetWorld();
	UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr;
	if (!Entities) { OutError = TEXT("manca il subsystem delle entita'"); return false; }
	if (Link.IsValid()) { Leave(); }
	FGeoHlaConfig Config;
	Config.Federation = Federation.IsEmpty() ? FString(TEXT("GeoWorld")) : Federation;
	FomModules.ParseIntoArray(Config.FomModules, TEXT(";"), true);
	Config.Connect = Connect;
	Config.FederateName = FederateName.IsEmpty() ? FString(TEXT("GeoWorld-IG")) : FederateName;
	TSharedRef<FGeoHlaLink, ESPMode::ThreadSafe> NewLink = MakeShared<FGeoHlaLink, ESPMode::ThreadSafe>(Config);
	const uint32 NewId = Entities->ReserveSourceId();
	if (!Entities->AddSource(MakeUnique<FGeoHlaSource>(NewId, NewLink), OutError)) { return false; }
	Link = NewLink;
	SourceId = NewId;
	bSentAll = false;
	Publisher.ForceNext();
	return true;
}

void UGeoHlaSubsystem::Leave()
{
	UWorld* World = GetWorld();
	UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr;
	if (Entities && Link.IsValid()) { Entities->RemoveSource(SourceId); }
	Link.Reset();
	bPublish = false;
}

void UGeoHlaSubsystem::SetPublishing(bool bInPublish)
{
	bPublish = bInPublish;
	bSentAll = false;
	Motion.Reset();
	Publisher.ForceNext();
}

void UGeoHlaSubsystem::Tick(float /*DeltaTime*/)
{
	if (!Link.IsValid()) { return; }
	UWorld* World = GetWorld();
	UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr;
	if (!Entities) { return; }
	if (!Entities->HasSource(SourceId))
	{
		Link.Reset();
		bPublish = false;
		return;
	}
	DrainEvents(*Entities);
	if (bPublish && Link->bJoined.load()) { Publish(FPlatformTime::Seconds()); }
}

FString UGeoHlaSubsystem::LabelOf(const Entities::FEntityKey& Key, UGeoEntitySubsystem& Entities) const
{
	FString Label;
	if (Key.Native == 0 || !Entities.GetEntityLabel(Key, Label) || Label.IsEmpty()) { return TEXT("(sconosciuto)"); }
	return Label;
}

void UGeoHlaSubsystem::DrainEvents(UGeoEntitySubsystem& Entities)
{
	UWorld* World = GetWorld();
	const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	if (!Georeference) { return; }
	const FGeoreferenceSnapshot Snapshot = Georeference->GetSnapshot();
	const Core::FMat3& Basis = Snapshot.Georeference.GetEcefToUeBasis();
	const auto ToWorld = [&Snapshot](const Core::FEcef& Ecef)
	{
		const Core::FUnrealPos P = Snapshot.Georeference.EcefToUnreal(Ecef);
		return FVector(P.X, P.Y, P.Z);
	};
	const auto Remember = [this](const FString& Line)
	{
		UE_LOG(LogGeoWorld, Log, TEXT("[GeoWorld] HLA: %s"), *Line);
		RecentEvents.Insert(Line, 0);
		if (RecentEvents.Num() > HlaRecentEvents) { RecentEvents.SetNum(HlaRecentEvents); }
	};
	Dis::FFireEvent Fire;
	while (Link->Fires.Dequeue(Fire))
	{
		++FiresSeen;
		const FVector Where = ToWorld(Fire.Location);
		const Core::FEcef V = Basis.Transform(Fire.Velocity);
		const FVector Velocity = FVector(V.X, V.Y, V.Z) * Units::MetersToUu;
		const FString Shooter = LabelOf(Fire.Shooter, Entities);
		if (World) { DrawDebugLine(World, Where, Where + Velocity.GetSafeNormal() * FMath::Max(1.0, Fire.RangeM) * Units::MetersToUu, FColor::Yellow, false, HlaEventDrawS, 0, 20.0f); }
		Remember(FString::Printf(TEXT("sparo di %s (%s)"), *Shooter, *HlaKindText(Fire.Munition)));
		OnFire.Broadcast(Where, Velocity, Shooter, HlaKindText(Fire.Munition));
	}
	Dis::FDetonationEvent Detonation;
	while (Link->Detonations.Dequeue(Detonation))
	{
		++DetonationsSeen;
		const FVector Where = ToWorld(Detonation.Location);
		const FString Shooter = LabelOf(Detonation.Shooter, Entities);
		if (World) { DrawDebugSphere(World, Where, static_cast<float>(HlaDetonationRadiusM * Units::MetersToUu), 16, FColor::Orange, false, HlaEventDrawS, 0, 10.0f); }
		Remember(FString::Printf(TEXT("detonazione di %s (%s): %s"), *Shooter, *HlaKindText(Detonation.Munition), UTF8_TO_TCHAR(Dis::DetonationResultName(Detonation.Result))));
		OnDetonation.Broadcast(Where, Shooter, HlaKindText(Detonation.Munition), static_cast<int32>(Detonation.Result));
	}
}

void UGeoHlaSubsystem::Publish(double Now)
{
	UWorld* World = GetWorld();
	APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
	const UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
	if (!Player || !Player->PlayerCameraManager || !Georeference)
	{
		PublishProblem = TEXT("serve il Play (la camera di un giocatore)");
		return;
	}
	PublishProblem.Reset();
	const FGeoreferenceSnapshot Snapshot = Georeference->GetSnapshot();
	const FQuat Rotation = Player->PlayerCameraManager->GetCameraRotation().Quaternion();
	const auto Axis = [](const FVector& V) { return Core::FEcef{ V.X, V.Y, V.Z }; };
	const Entities::FQuatD Orientation = Entities::OrientationFromActorAxes(Snapshot.Georeference.GetEcefToUeBasis(),
		Axis(Rotation.GetAxisX()), Axis(Rotation.GetAxisY()), Axis(Rotation.GetAxisZ()));
	const Entities::FEntityState Truth = Motion.Update(Snapshot.UnrealToEcef(Player->PlayerCameraManager->GetCameraLocation()), Orientation, Now);
	Entities::FEntityAppearance Look;
	Look.bEngineOn = true;
	const uint32 Bits = Dis::BitsFromAppearance(Look, Publisher.GetSettings().Kind);
	if (!Publisher.Decide(Truth, Bits)) { return; }
	// Tutti gli attributi la prima volta, al battito e quando cambia l'aspetto; se no solo Spatial.
	const FString Reason = UTF8_TO_TCHAR(Publisher.LastReason());
	const bool bAll = !bSentAll || Reason == TEXT("battito") || Reason == TEXT("aspetto") || Reason == TEXT("a richiesta");
	const Dis::FPublisher::FSettings& S = Publisher.GetSettings();
	Link->ToPublish.Enqueue(Hla::EncodeEntity(Truth, S.Algorithm, S.Kind, S.Id, S.Marking, S.Force, Look, bAll));
	bSentAll = true;
}

TArray<FString> UGeoHlaSubsystem::Describe() const
{
	TArray<FString> Lines;
	if (!IsRtiAvailable())
	{
		Lines.Add(TEXT("HLA: GeoWorld e' compilato SENZA un RTI. Imposta GEOWORLD_HLA_RTI (la cartella dell'RTI) e ricompila; oppure un gateway DIS-HLA e geo.Dis.Listen (docs/hla-design.md)"));
	}
	if (!Link.IsValid())
	{
		Lines.Add(TEXT("HLA: fuori. geo.Hla.Join [federazione] [moduli del FOM] [connessione]"));
		return Lines;
	}
	const FGeoHlaConfig& C = Link->GetConfig();
	Lines.Add(FString::Printf(TEXT("HLA: federazione '%s' come '%s'%s, %d moduli del FOM%s"), *C.Federation, *C.FederateName,
		Link->bJoined.load() ? TEXT(" (dentro)") : TEXT(" (sto entrando, o l'RTI ha detto di no: geo.Entities.List)"), C.FomModules.Num(),
		C.Connect.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(", connessione '%s'"), *C.Connect)));
	const FString Summary = Link->GetSummary();
	if (!Summary.IsEmpty()) { Lines.Add(TEXT("  ") + Summary); }
	Lines.Add(FString::Printf(TEXT("  eventi: %llu spari, %llu detonazioni; pubblico: %s%s"), static_cast<unsigned long long>(FiresSeen),
		static_cast<unsigned long long>(DetonationsSeen),
		bPublish ? *FString::Printf(TEXT("la camera, %llu aggiornamenti"), static_cast<unsigned long long>(Link->Published.load())) : TEXT("niente"),
		PublishProblem.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (%s)"), *PublishProblem)));
	for (int32 Index = 0; Index < RecentEvents.Num() && Index < 5; ++Index) { Lines.Add(TEXT("  ") + RecentEvents[Index]); }
	return Lines;
}

FString UGeoHlaSubsystem::DescribeForHud() const
{
	if (!Link.IsValid()) { return FString(); }
	return FString::Printf(TEXT("'%s'%s"), *Link->GetConfig().Federation, Link->bJoined.load() ? TEXT("") : TEXT(" (fuori)"));
}
