// =============================================================================
//  GeoHlaSubsystem.h -- GeoWorld in una federazione HLA (RPR-FOM 2.0).
//  STRATO: UNREAL.
//
//  geo.Hla.Join entra nella federazione (serve un RTI: docs/hla-design.md) e
//  registra la sorgente presso UGeoEntitySubsystem: le entita' degli altri
//  federati arrivano come quelle di DIS. Qui: gli spari e le detonazioni
//  (eventi per i Blueprint, segni a schermo) e la camera pubblicata come
//  un'entita' dell'RPR-FOM (con le stesse soglie di DIS: 1 m, 3 gradi, 5 s).
// =============================================================================
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "Dis/DisPublisher.h"

#include "GeoHlaSubsystem.generated.h"

class FGeoHlaLink;
class UGeoEntitySubsystem;

/** Uno sparo da un federato: dove, la velocita' (unita' Unreal al secondo), chi (il nome dell'oggetto), la munizione. */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_FourParams(FGeoHlaFireSignature, FVector, WorldLocation, FVector, Velocity, FString, Shooter, FString, Munition);
/** Una detonazione: dove, chi, la munizione, l'esito (lo stesso numero di DIS). */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_FourParams(FGeoHlaDetonationSignature, FVector, WorldLocation, FString, Shooter, FString, Munition, int32, Result);

UCLASS()
class GEOHLA_API UGeoHlaSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableInEditor() const override { return true; }

	/** Il modulo e' stato compilato con un RTI (GEOWORLD_HLA_RTI). */
	static bool IsRtiAvailable();

	/** Entra: la federazione, i moduli del FOM (separati da ';'), la connessione all'RTI, il nome del federato. */
	bool Join(const FString& Federation, const FString& FomModules, const FString& Connect, const FString& FederateName, FString& OutError);
	void Leave();
	bool IsJoined() const { return Link.IsValid(); }

	/** La camera del Play pubblicata come un'entita' dell'RPR-FOM. */
	void SetPublishing(bool bInPublish);
	bool IsPublishing() const { return bPublish; }

	UPROPERTY(BlueprintAssignable, Category = "GeoWorld|HLA")
	FGeoHlaFireSignature OnFire;
	UPROPERTY(BlueprintAssignable, Category = "GeoWorld|HLA")
	FGeoHlaDetonationSignature OnDetonation;

	TArray<FString> Describe() const;
	FString DescribeForHud() const;

private:
	void DrainEvents(UGeoEntitySubsystem& Entities);
	void Publish(double Now);
	FString LabelOf(const GeoWorld::Entities::FEntityKey& Key, UGeoEntitySubsystem& Entities) const;

	TSharedPtr<FGeoHlaLink, ESPMode::ThreadSafe> Link;
	uint32 SourceId = 0;
	bool bPublish = false;
	bool bSentAll = false;
	GeoWorld::Dis::FPublisher Publisher;
	GeoWorld::Dis::FMotionEstimator Motion;
	FString PublishProblem;
	uint64 FiresSeen = 0, DetonationsSeen = 0;
	TArray<FString> RecentEvents;
};
