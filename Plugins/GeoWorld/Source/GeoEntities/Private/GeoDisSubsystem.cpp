#include "GeoDisSubsystem.h"

#include "GeoCoreModule.h"
#include "GeoEntitySettings.h"
#include "GeoEntitySubsystem.h"
#include "Geo/GeoUnits.h"
#include "Georeference/GeoreferenceSubsystem.h"
#include "Sources/GeoDisSource.h"

#include "Camera/PlayerCameraManager.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "Misc/DateTime.h"

using namespace GeoWorld;

namespace
{
	/** Quanto resta a schermo il segno di uno sparo o di una detonazione, s. */
	constexpr float DisEventDrawS = 3.0f;
	/** Il raggio della sfera di una detonazione, m. */
	constexpr double DisDetonationRadiusM = 15.0;
	/** Quanti eventi tenere per geo.Dis.Events. */
	constexpr int32 DisRecentEvents = 20;

	FString DisKindText(const Entities::FEntityKind& Kind) { return UTF8_TO_TCHAR(Kind.Text().c_str()); }

	FVector DisToVector(const Core::FEcef& V) { return FVector(V.X, V.Y, V.Z); }
}

bool UGeoDisSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer)) { return false; }
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE || World->WorldType == EWorldType::Editor);
}

void UGeoDisSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Collection.InitializeDependency<UGeoEntitySubsystem>();
	Collection.InitializeDependency<UGeoreferenceSubsystem>();
	const UGeoEntitySettings* Settings = GetDefault<UGeoEntitySettings>();
	Dis::FEntityId Id;
	Id.Site = static_cast<uint16>(FMath::Clamp(Settings->DisSite, 1, 65534));
	Id.Application = static_cast<uint16>(FMath::Clamp(Settings->DisApplication, 1, 65534));
	Id.Entity = static_cast<uint16>(FMath::Clamp(Settings->DisEntity, 1, 65534));
	Entities::FEntityKind Kind;
	if (!Dis::ParseKindText(TCHAR_TO_UTF8(*Settings->DisPublishedKind), Kind))
	{
		UE_LOG(LogGeoWorld, Warning, TEXT("[GeoWorld] DIS: il tipo '%s' delle impostazioni non e' un tipo (sette numeri con i punti)"), *Settings->DisPublishedKind);
	}
	SetPublishedEntity(Id, Kind, Settings->DisMarking);
	const UWorld* World = GetWorld();
	if (Settings->bDisListenOnStart && World && World->IsGameWorld())
	{
		FString Error;
		if (!Listen(Settings->DisPort, Settings->DisExercise, Settings->DisAddress, Error)) { UE_LOG(LogGeoWorld, Warning, TEXT("[GeoWorld] DIS: %s"), *Error); }
		else if (Settings->bDisPublishOnStart) { SetPublishing(true); }
	}
}

void UGeoDisSubsystem::Deinitialize()
{
	Stop();
	Super::Deinitialize();
}

TStatId UGeoDisSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UGeoDisSubsystem, STATGROUP_Tickables);
}

// ============================================================================
//  Ascoltare
// ============================================================================

bool UGeoDisSubsystem::Listen(int32 Port, int32 Exercise, const FString& Address, FString& OutError)
{
	UWorld* World = GetWorld();
	UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr;
	if (!Entities) { OutError = TEXT("manca il subsystem delle entita'"); return false; }
	if (Link.IsValid())
	{
		if (Link->GetPort() == Port && Link->GetExercise() == Exercise && Link->GetAddress() == Address && Entities->HasSource(SourceId)) { return true; }
		Stop();
	}
	TSharedRef<FGeoDisLink, ESPMode::ThreadSafe> NewLink = MakeShared<FGeoDisLink, ESPMode::ThreadSafe>(Port, static_cast<uint8>(FMath::Clamp(Exercise, 0, 255)), Address);
	NewLink->bUseTimestamps.store(bUseTimestamps);
	NewLink->bClampGround.store(bClampGround);
	const Dis::FEntityId& Own = Publisher.GetSettings().Id;
	NewLink->OwnSiteApplication.store((static_cast<uint32>(Own.Site) << 16) | Own.Application);
	const uint32 NewId = Entities->ReserveSourceId();
	if (!Entities->AddSource(MakeUnique<FGeoDisSource>(NewId, NewLink), OutError)) { return false; }
	Link = NewLink;
	SourceId = NewId;
	Publisher.GetSettings().Exercise = static_cast<uint8>(FMath::Clamp(Exercise, 1, 255));
	Publisher.ForceNext();
	return true;
}

void UGeoDisSubsystem::Stop()
{
	UWorld* World = GetWorld();
	UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr;
	if (Entities && Link.IsValid()) { Entities->RemoveSource(SourceId); }
	if (Link.IsValid()) { Link->CloseSocket(); }
	Link.Reset();
	bPublish = false;
}

void UGeoDisSubsystem::SetPublishing(bool bInPublish)
{
	bPublish = bInPublish;
	Motion.Reset();
	Publisher.ForceNext();
}

void UGeoDisSubsystem::SetPublishedEntity(const Dis::FEntityId& Id, const Entities::FEntityKind& Kind, const FString& Marking)
{
	Dis::FPublisher::FSettings& S = Publisher.GetSettings();
	S.Id = Id;
	S.Kind = Kind;
	S.Marking = std::string(TCHAR_TO_UTF8(*Marking.Left(11)));
	Publisher.ForceNext();
	if (Link.IsValid()) { Link->OwnSiteApplication.store((static_cast<uint32>(Id.Site) << 16) | Id.Application); }
}

void UGeoDisSubsystem::SetUseTimestamps(bool bInUse)
{
	bUseTimestamps = bInUse;
	if (Link.IsValid()) { Link->bUseTimestamps.store(bInUse); }
}

void UGeoDisSubsystem::SetClampGround(bool bInClamp)
{
	bClampGround = bInClamp;
	if (Link.IsValid()) { Link->bClampGround.store(bInClamp); }
}

// ============================================================================
//  Il frame
// ============================================================================

void UGeoDisSubsystem::Tick(float /*DeltaTime*/)
{
	if (!Link.IsValid()) { return; }
	UWorld* World = GetWorld();
	UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr;
	if (!Entities) { return; }
	if (!Entities->HasSource(SourceId))
	{
		// geo.Entities.Stop ha fermato tutte le sorgenti: ci si ferma anche qui.
		Link->CloseSocket();
		Link.Reset();
		bPublish = false;
		return;
	}
	DrainEvents(*Entities);
	if (bPublish) { Publish(FPlatformTime::Seconds()); }
}

FString UGeoDisSubsystem::LabelOf(const Entities::FEntityKey& Key, UGeoEntitySubsystem& Entities) const
{
	// Il nome che l'entita' ha nel registro (il "marking" di DIS), se c'e'; se no il suo id.
	const FString Id = UTF8_TO_TCHAR(Dis::FEntityId::FromPacked(Key.Native).Text().c_str());
	FString Label;
	if (!Entities.GetEntityLabel(Key, Label) || Label.IsEmpty()) { return Id; }
	return Label == Id ? Id : FString::Printf(TEXT("%s (%s)"), *Label, *Id);
}

void UGeoDisSubsystem::Remember(const FString& Line)
{
	UE_LOG(LogGeoWorld, Log, TEXT("[GeoWorld] DIS: %s"), *Line);
	RecentEvents.Insert(Line, 0);
	if (RecentEvents.Num() > DisRecentEvents) { RecentEvents.SetNum(DisRecentEvents); }
}

void UGeoDisSubsystem::DrainEvents(UGeoEntitySubsystem& Entities)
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

	Dis::FFireEvent Fire;
	while (Link->Fires.Dequeue(Fire))
	{
		++FiresSeen;
		const FVector Where = ToWorld(Fire.Location);
		const FVector Velocity = DisToVector(Basis.Transform(Fire.Velocity)) * Units::MetersToUu;
		const FString Shooter = LabelOf(Fire.Shooter, Entities);
		const FString Munition = DisKindText(Fire.Munition);
		if (bDrawEvents && World)
		{
			DrawDebugLine(World, Where, Where + Velocity.GetSafeNormal() * FMath::Max(1.0, Fire.RangeM) * Units::MetersToUu, FColor::Yellow, false, DisEventDrawS, 0, 20.0f);
		}
		Remember(FString::Printf(TEXT("sparo di %s (%s), %.0f m/s, gittata %.0f m%s"), *Shooter, *Munition, Fire.Velocity.Length(), Fire.RangeM,
			Fire.bTarget ? *FString::Printf(TEXT(", bersaglio %s"), *LabelOf(Fire.Target, Entities)) : TEXT("")));
		OnFire.Broadcast(Where, Velocity, Shooter, Munition);
	}
	Dis::FDetonationEvent Detonation;
	while (Link->Detonations.Dequeue(Detonation))
	{
		++DetonationsSeen;
		const FVector Where = ToWorld(Detonation.Location);
		const FString Shooter = LabelOf(Detonation.Shooter, Entities);
		const FString Munition = DisKindText(Detonation.Munition);
		if (bDrawEvents && World)
		{
			DrawDebugSphere(World, Where, static_cast<float>(DisDetonationRadiusM * Units::MetersToUu), 16, FColor::Orange, false, DisEventDrawS, 0, 10.0f);
		}
		const FString ResultName = UTF8_TO_TCHAR(Dis::DetonationResultName(Detonation.Result));
		Remember(FString::Printf(TEXT("detonazione di %s (%s): %s%s"), *Shooter, *Munition,
			ResultName.IsEmpty() ? *FString::Printf(TEXT("esito %d"), static_cast<int32>(Detonation.Result)) : *ResultName,
			Detonation.bTarget ? *FString::Printf(TEXT(", su %s"), *LabelOf(Detonation.Target, Entities)) : TEXT("")));
		OnDetonation.Broadcast(Where, Shooter, Munition, static_cast<int32>(Detonation.Result));
	}
}

void UGeoDisSubsystem::Publish(double Now)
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
	const FVector Location = Player->PlayerCameraManager->GetCameraLocation();
	const FQuat Rotation = Player->PlayerCameraManager->GetCameraRotation().Quaternion();
	const auto Axis = [](const FVector& V) { return Core::FEcef{ V.X, V.Y, V.Z }; };
	const Entities::FQuatD Orientation = Entities::OrientationFromActorAxes(Snapshot.Georeference.GetEcefToUeBasis(),
		Axis(Rotation.GetAxisX()), Axis(Rotation.GetAxisY()), Axis(Rotation.GetAxisZ()));
	const Entities::FEntityState Truth = Motion.Update(Snapshot.UnrealToEcef(Location), Orientation, Now);
	// Il timestamp assoluto: i secondi dentro l'ora UTC (DIS li vuole cosi').
	const FDateTime Utc = FDateTime::UtcNow();
	const double SecondsInHour = Utc.GetMinute() * 60.0 + Utc.GetSecond() + Utc.GetMillisecond() / 1000.0;
	std::vector<uint8_t> Bytes;
	if (Publisher.Update(Truth, Dis::Appearance::PowerPlantOn, SecondsInHour, true, Bytes)) { Link->Send(Bytes); }
}

// ============================================================================
//  Diagnostica
// ============================================================================

TArray<FString> UGeoDisSubsystem::Describe() const
{
	TArray<FString> Lines;
	if (!Link.IsValid())
	{
		Lines.Add(TEXT("DIS: fermo. geo.Dis.Listen (e fuori: geoworld demo-dis --to 127.0.0.1)"));
		return Lines;
	}
	Lines.Add(FString::Printf(TEXT("DIS: porta %d, esercitazione %s, si pubblica verso %s%s"), Link->GetPort(),
		Link->GetExercise() == 0 ? TEXT("tutte") : *FString::FromInt(Link->GetExercise()), *Link->GetAddress(), Link->IsMulticast() ? TEXT(" (multicast)") : TEXT("")));
	const FString Summary = Link->GetSummary();
	Lines.Add(TEXT("  ") + (Summary.IsEmpty() ? FString(TEXT("nessuna PDU finora")) : Summary));
	Lines.Add(FString::Printf(TEXT("  timestamp %s; terra e persone %s; eventi: %llu spari, %llu detonazioni"),
		bUseTimestamps ? TEXT("usati") : TEXT("ignorati (vale l'arrivo)"), bClampGround ? TEXT("appoggiati al nostro terreno") : TEXT("dove dicono loro"),
		static_cast<unsigned long long>(FiresSeen), static_cast<unsigned long long>(DetonationsSeen)));
	const Dis::FPublisher::FSettings& S = Publisher.GetSettings();
	if (bPublish)
	{
		Lines.Add(FString::Printf(TEXT("  pubblico la camera: %s '%s' tipo %s, %llu PDU (%llu mandate, %llu errori), l'ultima per: %s%s"),
			UTF8_TO_TCHAR(S.Id.Text().c_str()), UTF8_TO_TCHAR(S.Marking.c_str()), *DisKindText(S.Kind), static_cast<unsigned long long>(Publisher.Sent()),
			static_cast<unsigned long long>(Link->Sent.load()), static_cast<unsigned long long>(Link->SendErrors.load()), UTF8_TO_TCHAR(Publisher.LastReason()),
			PublishProblem.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (%s)"), *PublishProblem)));
	}
	else
	{
		Lines.Add(FString::Printf(TEXT("  non pubblico (geo.Dis.Publish 1: la camera come %s '%s')"), UTF8_TO_TCHAR(S.Id.Text().c_str()), UTF8_TO_TCHAR(S.Marking.c_str())));
	}
	return Lines;
}

TArray<FString> UGeoDisSubsystem::DescribeEvents(int32 MaxLines) const
{
	TArray<FString> Lines;
	if (RecentEvents.Num() == 0) { Lines.Add(TEXT("DIS: nessuno sparo, nessuna detonazione")); }
	for (int32 Index = 0; Index < RecentEvents.Num() && Index < MaxLines; ++Index) { Lines.Add(RecentEvents[Index]); }
	return Lines;
}

FString UGeoDisSubsystem::DescribeForHud() const
{
	if (!Link.IsValid()) { return FString(); }
	return FString::Printf(TEXT("porta %d%s"), Link->GetPort(),
		bPublish ? *FString::Printf(TEXT(", pubblico %s"), UTF8_TO_TCHAR(Publisher.GetSettings().Marking.c_str())) : TEXT(""));
}
